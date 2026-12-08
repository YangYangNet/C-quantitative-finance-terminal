#include <qft/market_ctp/ctp_feed.hpp>

#include <qft/core/decimal.hpp>
#include <qft/market/snapshot_throttle.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

namespace qft::market_ctp {
namespace {

constexpr std::int64_t kStaleThresholdNs = 5'000'000'000LL;
constexpr int kQueueDrainBatch = 256;

std::int64_t steady_ns() noexcept {
  return std::chrono::duration_cast<std::chrono::nanoseconds>(
             std::chrono::steady_clock::now().time_since_epoch())
      .count();
}

struct SharedStats {
  std::atomic<std::uint64_t> msgs_total{0};
  std::atomic<std::uint64_t> decode_errors{0};
  std::atomic<std::uint64_t> reconnect_count{0};
  std::atomic<std::uint64_t> dropped_ticks{0};
  std::atomic<std::uint64_t> timestamp_regressions{0};
  std::atomic<std::uint64_t> snapshots{0};
  std::atomic<std::uint64_t> timer_ticks{0};
  std::atomic<std::int64_t> last_msg_ts{0};
};

struct RawQuote {
  std::uint64_t epoch = 0;
  CtpDepthMarketData data;
};

struct RawInstrument {
  std::uint64_t epoch = 0;
  CtpInstrument data;
};

struct SymbolState {
  bool initialized = false;
  std::string trading_day;
  std::int64_t volume = 0;
  std::int64_t open_interest = 0;
  // 真实行情自带累计成交额，优先差分它；只有当它不可用时才回退到
  // 价格 × 成交量差分 × 合约乘数（桩头/旧柜台）。
  std::int64_t turnover_raw = 0;
  std::int64_t turnover_delta = 0;
  bool has_turnover = false;
  // 合约乘数缓存：只在建状态/换交易日或合约表回填时取一次，
  // 避免每笔 tick 都去抢 instrument_mutex_。
  int volume_multiple = 1;
};

struct InstrumentInfo {
  std::string name_utf8;
  int volume_multiple = 1;  // CTP VolumeMultiple；未查到时按 1（不虚增成交额）
};

}  // namespace

struct CtpFeed::Impl final : CtpMdEvents {
  Impl(std::unique_ptr<CtpMdApiAdapter> adapter, CtpLoginConfig config,
       std::vector<std::string> symbols, int snapshot_hz,
       std::chrono::milliseconds reconnect_base_delay, std::size_t queue_capacity,
       CtpSessionCalendar calendar, CtpWallClock wall_clock,
       std::chrono::milliseconds stale_reconnect_after)
      : adapter_(std::move(adapter)),
        config_(std::move(config)),
        symbols_(std::move(symbols)),
        calendar_(std::move(calendar)),
        wall_clock_(std::move(wall_clock)),
        stale_reconnect_ns_(static_cast<std::int64_t>(stale_reconnect_after.count()) *
                            1'000'000LL),
        base_backoff_ms_(static_cast<std::uint64_t>(reconnect_base_delay.count())),
        backoff_ms_(base_backoff_ms_),
        snapshot_interval_ns_((1'000'000'000LL /
                               (snapshot_hz > 0 ? snapshot_hz : 30)) /
                              1'000'000LL * 1'000'000LL),
        throttle_(snapshot_hz),
        ticks_(queue_capacity),
        raw_quotes_(queue_capacity),
        raw_instruments_(queue_capacity) {}

  ~Impl() override { stop(); }

  [[nodiscard]] qft::core::Result<void> start() {
    if (running_.exchange(true)) return qft::core::Result<void>::ok();
    stopping_.store(false, std::memory_order_release);
    started_ns_.store(steady_ns(), std::memory_order_relaxed);
    request_state(qft::market::FeedState::Connecting);
    worker_ = std::thread([this] { worker_loop(); });
    return qft::core::Result<void>::ok();
  }

  void stop() noexcept {
    if (!running_.exchange(false)) return;
    stopping_.store(true, std::memory_order_release);
    cv_.notify_all();
    if (worker_.joinable()) worker_.join();
    adapter_->disconnect();
  }

  [[nodiscard]] qft::core::Result<void> subscribe(const std::string& stream) {
    std::string symbol = stream;
    if (symbol.starts_with("ctp:")) symbol.erase(0, 4);
    if (symbol.empty()) {
      return qft::core::Result<void>::fail(qft::core::make_error(
          qft::core::Status::config_parse_error, "CTP subscribe 收到空合约名"));
    }
    {
      std::lock_guard<std::mutex> lock(symbols_mutex_);
      if (std::find(symbols_.begin(), symbols_.end(), symbol) == symbols_.end()) {
        symbols_.push_back(std::move(symbol));
      }
    }
    needs_resubscribe_.store(true, std::memory_order_release);
    cv_.notify_all();
    return qft::core::Result<void>::ok();
  }

  void unsubscribe(const std::string& stream) {
    std::string symbol = stream;
    if (symbol.starts_with("ctp:")) symbol.erase(0, 4);
    {
      std::lock_guard<std::mutex> lock(symbols_mutex_);
      symbols_.erase(std::remove(symbols_.begin(), symbols_.end(), symbol), symbols_.end());
    }
    // CTP 没有逐合约退订报文；重订当前集合就是本层能给出的最接近语义。
    needs_resubscribe_.store(true, std::memory_order_release);
    cv_.notify_all();
  }

  void set_sink(qft::market::MarketDataSink* sink) noexcept {
    sink_.store(sink, std::memory_order_release);
    state_dirty_.store(true, std::memory_order_release);
    cv_.notify_all();
  }

  [[nodiscard]] qft::market::FeedState state() const noexcept {
    return state_.load(std::memory_order_acquire);
  }

  [[nodiscard]] qft::market::FeedStats stats() const noexcept {
    qft::market::FeedStats out;
    out.msgs_total = stats_.msgs_total.load(std::memory_order_relaxed);
    out.decode_errors = stats_.decode_errors.load(std::memory_order_relaxed);
    out.reconnect_count = stats_.reconnect_count.load(std::memory_order_relaxed);
    out.dropped_ticks = stats_.dropped_ticks.load(std::memory_order_relaxed);
    out.timestamp_regressions = stats_.timestamp_regressions.load(std::memory_order_relaxed);
    out.snapshots = stats_.snapshots.load(std::memory_order_relaxed);
    out.timer_ticks = stats_.timer_ticks.load(std::memory_order_relaxed);
    out.last_msg_ts = stats_.last_msg_ts.load(std::memory_order_relaxed);
    const auto elapsed_ns = steady_ns() - started_ns_.load(std::memory_order_relaxed);
    if (elapsed_ns > 1'000'000'000LL) {
      out.msgs_per_sec = out.msgs_total /
                         static_cast<std::uint64_t>(elapsed_ns / 1'000'000'000LL);
    }
    return out;
  }

  [[nodiscard]] qft::market::MarketSnapshot snapshot() const noexcept {
    return throttle_.latest();
  }

  [[nodiscard]] qft::market::BoundedQueue<CtpTick>& ctp_tick_queue() noexcept { return ticks_; }

  [[nodiscard]] std::optional<std::string> instrument_name(std::string_view symbol) const {
    std::lock_guard<std::mutex> lock(instrument_mutex_);
    const auto it = instrument_info_.find(std::string(symbol));
    if (it == instrument_info_.end()) return std::nullopt;
    return it->second.name_utf8;
  }

  [[nodiscard]] std::uint64_t volume_resets() const noexcept {
    return volume_resets_.load(std::memory_order_relaxed);
  }

  [[nodiscard]] std::uint64_t request_errors() const noexcept {
    return request_errors_.load(std::memory_order_relaxed);
  }

  [[nodiscard]] std::uint64_t subscribe_confirmed() const noexcept {
    return subscribe_confirmed_.load(std::memory_order_relaxed);
  }

  [[nodiscard]] std::uint64_t subscribe_failures() const noexcept {
    return subscribe_failures_.load(std::memory_order_relaxed);
  }

  [[nodiscard]] bool idle() const noexcept { return idle_.load(std::memory_order_acquire); }

  // ---- CtpMdEvents：厂商回调只写原子量/有界队列，绝不碰 sink 或业务状态 ----
  void on_ctp_front_connected() noexcept override {
    backoff_ms_.store(base_backoff_ms_, std::memory_order_relaxed);
    // SPI 回调只置标志；ReqUserLogin 必须由工作线程发起，避免 API 重入。
    needs_login_.store(true, std::memory_order_release);
    request_state(qft::market::FeedState::Connected);
  }

  void on_ctp_front_disconnected(std::int32_t reason) noexcept override {
    (void)reason;
    session_epoch_.fetch_add(1, std::memory_order_acq_rel);
    reset_baselines_.store(true, std::memory_order_release);
    clear_instruments_.store(true, std::memory_order_release);
    needs_query_.store(true, std::memory_order_release);
    needs_resubscribe_.store(true, std::memory_order_release);
    throttle_.clear();
    reset_snapshot_emission_.store(true, std::memory_order_release);
    request_state(qft::market::FeedState::Disconnected);
    schedule_reconnect();
  }

  void on_ctp_login_succeeded() noexcept override {
    needs_query_.store(true, std::memory_order_release);
    needs_resubscribe_.store(true, std::memory_order_release);
    last_activity_ns_.store(steady_ns(), std::memory_order_relaxed);
    request_state(qft::market::FeedState::Subscribed);
  }

  void on_ctp_login_failed(std::string_view reason) noexcept override {
    (void)reason;
    request_state(qft::market::FeedState::Failed);
    schedule_reconnect();
  }

  void on_ctp_request_error(int error_id, std::string_view message) noexcept override {
    (void)error_id;
    (void)message;
    // 查询无权限/订阅流控不是登录失败：只计数，保持 Subscribed。
    request_errors_.fetch_add(1, std::memory_order_relaxed);
  }

  void on_ctp_subscribe_result(int error_id, std::string_view message,
                               bool confirmed) noexcept override {
    (void)error_id;
    (void)message;
    if (confirmed) {
      subscribe_confirmed_.fetch_add(1, std::memory_order_relaxed);
    } else {
      subscribe_failures_.fetch_add(1, std::memory_order_relaxed);
      request_errors_.fetch_add(1, std::memory_order_relaxed);
    }
  }

  void on_ctp_rtn_instrument(const CtpInstrument& instrument) noexcept override {
    if (stopping_.load(std::memory_order_acquire)) return;
    RawInstrument raw{session_epoch_.load(std::memory_order_relaxed), instrument};
    if (!raw_instruments_.try_push(raw)) {
      stats_.dropped_ticks.fetch_add(1, std::memory_order_relaxed);
    }
    cv_.notify_all();
  }

  void on_ctp_rtn_depth_market_data(const CtpDepthMarketData& data) noexcept override {
    if (stopping_.load(std::memory_order_acquire)) return;
    RawQuote raw{session_epoch_.load(std::memory_order_relaxed), data};
    if (!raw_quotes_.try_push(raw)) {
      stats_.dropped_ticks.fetch_add(1, std::memory_order_relaxed);
    }
    cv_.notify_all();
  }

 private:
  void request_state(qft::market::FeedState next) noexcept {
    state_.store(next, std::memory_order_release);
    pending_state_.store(next, std::memory_order_relaxed);
    state_dirty_.store(true, std::memory_order_release);
    cv_.notify_all();
  }

  void schedule_reconnect() noexcept {
    if (stopping_.load(std::memory_order_acquire)) return;
    const auto delay_ms = backoff_ms_.load(std::memory_order_relaxed);
    backoff_ms_.store(std::min<std::uint64_t>(delay_ms * 2, 30'000),
                      std::memory_order_relaxed);
    stats_.reconnect_count.fetch_add(1, std::memory_order_relaxed);
    reconnect_due_ns_.store(steady_ns() + static_cast<std::int64_t>(delay_ms) * 1'000'000LL,
                            std::memory_order_release);
    cv_.notify_all();
  }

  [[nodiscard]] std::vector<std::string> symbols_snapshot() const {
    std::lock_guard<std::mutex> lock(symbols_mutex_);
    return symbols_;
  }

  void emit_state_if_dirty() noexcept {
    // request_state 的 release 先写 pending_state_ 再置 dirty；这里 acq_rel
    // exchange 看到 dirty 时必能看到对应的 pending_state_，没有丢状态窗口。
    if (!state_dirty_.exchange(false, std::memory_order_acq_rel)) return;
    if (auto* sink = sink_.load(std::memory_order_acquire)) {
      sink->on_state(pending_state_.load(std::memory_order_relaxed));
    }
  }

  void worker_loop() noexcept {
    adapter_->set_events(this);
    const auto initial = adapter_->connect(config_);
    if (!initial) {
      request_state(qft::market::FeedState::Failed);
      schedule_reconnect();
    }
    last_activity_ns_.store(steady_ns(), std::memory_order_relaxed);

    while (!stopping_.load(std::memory_order_acquire)) {
      const auto now = steady_ns();
      emit_state_if_dirty();

      if (reset_baselines_.exchange(false, std::memory_order_acq_rel)) {
        symbol_states_.clear();
      }
      if (clear_instruments_.exchange(false, std::memory_order_acq_rel)) {
        std::lock_guard<std::mutex> lock(instrument_mutex_);
        instrument_info_.clear();
      }
      if (reset_snapshot_emission_.exchange(false, std::memory_order_acq_rel)) {
        has_emitted_snapshot_ = false;
      }

      process_instrument_queue();
      process_quote_queue();

      if (needs_login_.exchange(false, std::memory_order_acq_rel)) {
        adapter_->login();
      }
      if (needs_query_.exchange(false, std::memory_order_acq_rel)) {
        const auto symbols = symbols_snapshot();
        if (!symbols.empty()) adapter_->query_instruments(symbols);
      }
      if (needs_resubscribe_.exchange(false, std::memory_order_acq_rel)) {
        const auto symbols = symbols_snapshot();
        if (!symbols.empty()) adapter_->subscribe(symbols);
      }

      handle_reconnect(now);
      handle_stale(now);
      if (now >= next_snapshot_ns_) {
        publish_snapshot();
        next_snapshot_ns_ = steady_ns() + snapshot_interval_ns_;
      }

      // 事件驱动等待：回调会 notify，定时器只需等到下一次 30Hz 快照/重连期限，
      // 不再每秒空转 1000 次。
      const auto now_after_work = steady_ns();
      auto deadline_ns = std::min(next_snapshot_ns_, now_after_work + snapshot_interval_ns_);
      const auto reconnect_at = reconnect_due_ns_.load(std::memory_order_acquire);
      if (reconnect_at != 0) deadline_ns = std::min(deadline_ns, reconnect_at);
      deadline_ns = std::max(deadline_ns, now_after_work);
      std::unique_lock<std::mutex> lock(cv_mutex_);
      cv_.wait_until(
          lock,
          std::chrono::steady_clock::time_point(std::chrono::nanoseconds(deadline_ns)),
          [this, reconnect_at] {
            return stopping_.load(std::memory_order_acquire) ||
                   reconnect_due_ns_.load(std::memory_order_acquire) != reconnect_at ||
                   needs_login_.load(std::memory_order_acquire) ||
                   needs_query_.load(std::memory_order_acquire) ||
                   needs_resubscribe_.load(std::memory_order_acquire) ||
                   state_dirty_.load(std::memory_order_acquire);
          });
    }
    emit_state_if_dirty();
  }

  void handle_reconnect(std::int64_t now) noexcept {
    auto due = reconnect_due_ns_.load(std::memory_order_acquire);
    if (due == 0 || now < due) return;
    if (!reconnect_due_ns_.compare_exchange_strong(due, 0, std::memory_order_acq_rel)) return;
    request_state(qft::market::FeedState::Connecting);
    const auto result = adapter_->connect(config_);
    if (!result) {
      request_state(qft::market::FeedState::Failed);
      schedule_reconnect();
    }
  }

  void handle_stale(std::int64_t now) noexcept {
    const auto current = state_.load(std::memory_order_acquire);
    if (current != qft::market::FeedState::Subscribed &&
        current != qft::market::FeedState::Stale) {
      return;
    }
    const auto last = last_activity_ns_.load(std::memory_order_relaxed);
    if (last == 0) return;
    // 两个条件互相独立：是否休市看"现在"的墙钟交易时段，是否超时看
    // now - last_activity。绝不能用最后一条 tick 的时间判休市：15:00 静默
    // 断线后那个时间永远是休市，会导致整个夜盘都不重连且不报错。
    const auto wall_now = wall_clock_ ? wall_clock_() : std::chrono::system_clock::now();
    const bool idle = !calendar_.is_active_at(wall_now);
    idle_.store(idle, std::memory_order_release);
    if (idle) {
      if (current == qft::market::FeedState::Stale) {
        request_state(qft::market::FeedState::Subscribed);
      }
      return;
    }
    if (now - last >= stale_reconnect_ns_) {
      throttle_.clear();
      reset_snapshot_emission_.store(true, std::memory_order_release);
      last_activity_ns_.store(0, std::memory_order_relaxed);
      request_state(qft::market::FeedState::Disconnected);
      schedule_reconnect();
    } else if (now - last >= kStaleThresholdNs &&
               current != qft::market::FeedState::Stale) {
      request_state(qft::market::FeedState::Stale);
    }
  }

  void process_instrument_queue() noexcept {
    const auto epoch = session_epoch_.load(std::memory_order_relaxed);
    RawInstrument raw;
    for (int i = 0; i < kQueueDrainBatch; ++i) {
      const auto status = raw_instruments_.wait_pop_for(std::chrono::milliseconds(0), &raw);
      if (status != qft::market::BoundedQueue<RawInstrument>::PopStatus::Value) break;
      if (raw.epoch != epoch) continue;  // 断线前的合约表不能污染重连后的新会话
      const auto name = gbk_to_utf8(raw.data.name_gbk);
      if (!name) {
        stats_.decode_errors.fetch_add(1, std::memory_order_relaxed);
        continue;
      }
      std::lock_guard<std::mutex> lock(instrument_mutex_);
      InstrumentInfo& info = instrument_info_[raw.data.symbol];
      info.name_utf8 = *name;
      info.volume_multiple = raw.data.volume_multiple > 0 ? raw.data.volume_multiple : 1;
      // 合约表在 worker 线程回填，symbol_states_ 也是 worker 独占；
      // 同步缓存乘数，后续 tick 不再需要查表/加锁。
      if (auto it = symbol_states_.find(raw.data.symbol); it != symbol_states_.end()) {
        it->second.volume_multiple = info.volume_multiple;
      }
    }
  }

  void process_quote_queue() noexcept {
    const auto epoch = session_epoch_.load(std::memory_order_relaxed);
    RawQuote raw;
    for (int i = 0; i < kQueueDrainBatch; ++i) {
      const auto status = raw_quotes_.wait_pop_for(std::chrono::milliseconds(0), &raw);
      if (status != qft::market::BoundedQueue<RawQuote>::PopStatus::Value) break;
      if (raw.epoch == epoch) process_quote(raw.data);
    }
  }

  void process_quote(const CtpDepthMarketData& data) noexcept {
    // ts 用自然日 ActionDay；TradingDay 只留给 bar 归属，绝不参与时间轴。
    const auto ts = ctp_session_time_ns(data.action_day, data.update_time,
                                        data.update_millisec);
    const auto last = ctp_price_to_raw(data.last_price);
    if (!ts || !last) {
      stats_.decode_errors.fetch_add(1, std::memory_order_relaxed);
      return;
    }
    // 部分合约无买一/卖一；用最新成交价兜底，不能把 0 当免费价格推给 UI。
    const auto bid = data.bid_price1 > 0.0 ? ctp_price_to_raw(data.bid_price1) : last;
    const auto ask = data.ask_price1 > 0.0 ? ctp_price_to_raw(data.ask_price1) : last;
    if (!bid || !ask) {
      stats_.decode_errors.fetch_add(1, std::memory_order_relaxed);
      return;
    }
    // CTP Volume/OpenInterest 是当日累计值，必须做差分；换交易日或重连后的
    // 累计归零不能产生负成交，置 0 并计数，让验收日志能解释跳变。
    std::int64_t volume_delta = 0;
    std::int64_t oi_delta = 0;
    // 真实 CTP 深度行情自带当日累计成交额（元），是权威口径；桩头/旧柜台
    // 没有该字段时再回退到价格 × 手数 × 乘数。
    const auto raw_turnover =
        data.turnover > 0.0 ? ctp_price_to_raw(data.turnover) : std::nullopt;
    SymbolState& state = symbol_states_[data.symbol];
    if (!state.initialized || state.trading_day != data.trading_day) {
      state.initialized = true;
      state.trading_day = data.trading_day;
      state.volume = data.volume;
      state.open_interest = data.open_interest;
      state.has_turnover = raw_turnover.has_value();
      state.turnover_raw = raw_turnover.value_or(0);
      state.turnover_delta = 0;
      state.volume_multiple = lookup_volume_multiple(data.symbol);
    } else {
      volume_delta = data.volume - state.volume;
      oi_delta = data.open_interest - state.open_interest;
      if (volume_delta < 0) {
        ++volume_resets_;
        volume_delta = 0;
      }
      // 减仓是正常业务：OpenInterest 负增量必须原样保留，不能算累计量重置。
      state.volume = data.volume;
      state.open_interest = data.open_interest;
      if (state.has_turnover && raw_turnover) {
        const auto delta = *raw_turnover - state.turnover_raw;
        if (delta < 0) {
          ++volume_resets_;  // 换日/重连导致成交额归零，必须能在日志里解释
          state.turnover_delta = 0;
        } else {
          state.turnover_delta = delta;
        }
        state.turnover_raw = *raw_turnover;
      } else {
        state.turnover_delta = 0;  // 用下面的回退公式
      }
    }

    CtpTick tick;
    tick.base.ts = *ts;
    tick.base.symbol = data.symbol;
    tick.base.bid_price_raw = *bid;
    tick.base.bid_qty_raw = data.bid_volume1;
    tick.base.ask_price_raw = *ask;
    tick.base.ask_qty_raw = data.ask_volume1;
    tick.trading_day = data.trading_day;
    tick.instrument_name_utf8 = lookup_instrument_name(data.symbol);
    tick.last_price_raw = *last;
    tick.volume_delta = volume_delta;
    // 真实 CTP 直接给累计成交额，差分即元；没有该字段时才用
    // 价格 × 手数 × 合约乘数回退（乘数已在 SymbolState 缓存，不在每 tick 抢锁）。
    // price_raw 已是 1e-8 定点，饱和乘避免大数溢出。
    tick.volume_multiple = state.volume_multiple;
    if (state.has_turnover && raw_turnover) {
      tick.turnover_delta = state.turnover_delta;
    } else {
      const auto notional_lots = qft::core::saturated_mul(volume_delta, tick.volume_multiple);
      tick.turnover_delta = qft::core::saturated_mul(*last, notional_lots);
    }
    tick.open_interest = data.open_interest;
    tick.open_interest_delta = oi_delta;
    if (!ticks_.try_push(tick)) {
      stats_.dropped_ticks.fetch_add(1, std::memory_order_relaxed);
    }

    const qft::market::MarketSnapshot snap{*ts, data.symbol, *bid, *ask};
    if (!throttle_.observe(snap, "ctp")) {
      stats_.timestamp_regressions.fetch_add(1, std::memory_order_relaxed);
    }
    stats_.msgs_total.fetch_add(1, std::memory_order_relaxed);
    stats_.last_msg_ts.store(*ts, std::memory_order_relaxed);
    last_activity_ns_.store(steady_ns(), std::memory_order_relaxed);
    if (auto* sink = sink_.load(std::memory_order_acquire)) sink->on_tick(tick.base);
  }

  [[nodiscard]] std::string lookup_instrument_name(std::string_view symbol) const {
    std::lock_guard<std::mutex> lock(instrument_mutex_);
    const auto it = instrument_info_.find(std::string(symbol));
    return it == instrument_info_.end() ? std::string{} : it->second.name_utf8;
  }

  [[nodiscard]] int lookup_volume_multiple(std::string_view symbol) const noexcept {
    std::lock_guard<std::mutex> lock(instrument_mutex_);
    const auto it = instrument_info_.find(std::string(symbol));
    return it == instrument_info_.end() ? 1 : it->second.volume_multiple;
  }

  void publish_snapshot() noexcept {
    stats_.timer_ticks.fetch_add(1, std::memory_order_relaxed);
    const auto current = state_.load(std::memory_order_acquire);
    if (current != qft::market::FeedState::Subscribed &&
        current != qft::market::FeedState::Stale) {
      return;
    }
    const auto snap = throttle_.latest();
    if (snap.symbol.empty()) return;
    if (has_emitted_snapshot_ && last_emitted_.ts == snap.ts &&
        last_emitted_.symbol == snap.symbol &&
        last_emitted_.bid_price_raw == snap.bid_price_raw &&
        last_emitted_.ask_price_raw == snap.ask_price_raw) {
      return;  // 断流期间不能把同一快照反复计成新推送
    }
    has_emitted_snapshot_ = true;
    last_emitted_ = snap;
    stats_.snapshots.fetch_add(1, std::memory_order_relaxed);
    if (auto* sink = sink_.load(std::memory_order_acquire)) sink->on_snapshot(snap);
  }

  std::unique_ptr<CtpMdApiAdapter> adapter_;
  CtpLoginConfig config_;
  std::vector<std::string> symbols_;
  mutable std::mutex symbols_mutex_;
  std::atomic<qft::market::MarketDataSink*> sink_{nullptr};
  std::atomic<qft::market::FeedState> state_{qft::market::FeedState::Disconnected};
  std::atomic<qft::market::FeedState> pending_state_{qft::market::FeedState::Disconnected};
  std::atomic<bool> state_dirty_{false};
  SharedStats stats_;
  CtpSessionCalendar calendar_;
  CtpWallClock wall_clock_;
  const std::int64_t stale_reconnect_ns_ = 20'000'000'000LL;
  std::atomic<bool> idle_{false};
  std::atomic<std::uint64_t> volume_resets_{0};
  std::atomic<std::uint64_t> request_errors_{0};
  std::atomic<std::uint64_t> subscribe_confirmed_{0};
  std::atomic<std::uint64_t> subscribe_failures_{0};
  std::atomic<std::int64_t> started_ns_{0};
  std::atomic<std::int64_t> last_activity_ns_{0};
  std::atomic<std::uint64_t> session_epoch_{0};
  std::atomic<std::int64_t> reconnect_due_ns_{0};
  const std::uint64_t base_backoff_ms_ = 1000;
  std::atomic<std::uint64_t> backoff_ms_{0};
  const std::int64_t snapshot_interval_ns_ = 33'000'000LL;

  qft::market::SnapshotThrottle throttle_;
  qft::market::BoundedQueue<CtpTick> ticks_;
  qft::market::BoundedQueue<RawQuote> raw_quotes_;
  qft::market::BoundedQueue<RawInstrument> raw_instruments_;
  std::unordered_map<std::string, InstrumentInfo> instrument_info_;
  mutable std::mutex instrument_mutex_;
  std::unordered_map<std::string, SymbolState> symbol_states_;  // worker 独占

  std::atomic<bool> needs_login_{false};
  std::atomic<bool> needs_query_{false};
  std::atomic<bool> needs_resubscribe_{false};
  std::atomic<bool> reset_baselines_{false};
  std::atomic<bool> clear_instruments_{false};
  std::atomic<bool> reset_snapshot_emission_{false};
  std::atomic<bool> running_{false};
  std::atomic<bool> stopping_{true};
  std::mutex cv_mutex_;
  std::condition_variable cv_;
  std::thread worker_;

  // 以下字段只由 worker 线程读写；回调只能置上面的原子量或队列。
  std::int64_t next_snapshot_ns_ = 0;
  bool has_emitted_snapshot_ = false;
  qft::market::MarketSnapshot last_emitted_;
};

CtpFeed::CtpFeed(std::unique_ptr<CtpMdApiAdapter> adapter, CtpLoginConfig config,
                 std::vector<std::string> symbols, int snapshot_hz,
                 std::chrono::milliseconds reconnect_base_delay, std::size_t queue_capacity,
                 CtpSessionCalendar calendar, CtpWallClock wall_clock,
                 std::chrono::milliseconds stale_reconnect_after)
    : impl_(std::make_unique<Impl>(std::move(adapter), std::move(config), std::move(symbols),
                                   snapshot_hz, reconnect_base_delay, queue_capacity,
                                   std::move(calendar), std::move(wall_clock),
                                   stale_reconnect_after)) {}

CtpFeed::~CtpFeed() { stop(); }

qft::core::Result<void> CtpFeed::start() { return impl_->start(); }

void CtpFeed::stop() noexcept { impl_->stop(); }

qft::core::Result<void> CtpFeed::subscribe(const std::string& stream) {
  return impl_->subscribe(stream);
}

void CtpFeed::unsubscribe(const std::string& stream) { impl_->unsubscribe(stream); }

void CtpFeed::set_sink(qft::market::MarketDataSink* sink) { impl_->set_sink(sink); }

qft::market::FeedState CtpFeed::state() const noexcept { return impl_->state(); }

qft::market::FeedStats CtpFeed::stats() const noexcept { return impl_->stats(); }

qft::market::MarketSnapshot CtpFeed::snapshot() const noexcept { return impl_->snapshot(); }

qft::market::BoundedQueue<CtpTick>& CtpFeed::ctp_tick_queue() noexcept {
  return impl_->ctp_tick_queue();
}

std::optional<std::string> CtpFeed::instrument_name(std::string_view symbol) const {
  return impl_->instrument_name(symbol);
}

std::uint64_t CtpFeed::volume_resets() const noexcept { return impl_->volume_resets(); }

std::uint64_t CtpFeed::request_errors() const noexcept { return impl_->request_errors(); }

std::uint64_t CtpFeed::subscribe_confirmed() const noexcept {
  return impl_->subscribe_confirmed();
}

std::uint64_t CtpFeed::subscribe_failures() const noexcept {
  return impl_->subscribe_failures();
}

bool CtpFeed::idle() const noexcept { return impl_->idle(); }

}  // namespace qft::market_ctp
