#include <qft/market_ctp/ctp_feed.hpp>
#include <qft/market_ctp/ctp_md_api.hpp>
#include <qft/market_ctp/ctp_types.hpp>
#include <qft/storage/reference_data.hpp>

#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

using namespace std::chrono_literals;

namespace {

using qft::market::FeedState;
using qft::market::MarketDataSink;
using qft::market::MarketSnapshot;
using qft::market::MarketTick;
using qft::market_ctp::CtpDepthMarketData;
using qft::market_ctp::CtpFeed;
using qft::market_ctp::CtpInstrument;
using qft::market_ctp::CtpLoginConfig;
using qft::market_ctp::CtpMdApiAdapter;
using qft::market_ctp::CtpMdEvents;
using qft::market_ctp::CtpTick;

class FakeAdapter final : public CtpMdApiAdapter {
 public:
  void set_events(CtpMdEvents* events) noexcept override { events_.store(events); }

  qft::core::Result<void> connect(const CtpLoginConfig&) override {
    connect_calls_.fetch_add(1);
    if (auto* events = events_.load()) events->on_ctp_front_connected();
    return qft::core::Result<void>::ok();
  }

  void login() override {
    login_calls_.fetch_add(1);
    if (auto* events = events_.load()) events->on_ctp_login_succeeded();
  }

  void subscribe(const std::vector<std::string>& symbols) override {
    {
      std::lock_guard<std::mutex> lock(mutex_);
      subscribed_ = symbols;
    }
    subscribe_calls_.fetch_add(1);
    // 与真实 SDK 一致：同步返回非 0 时立即发一条失败诊断。
    const int result = subscribe_send_result_.load();
    if (result != 0) {
      if (auto* events = events_.load()) {
        events->on_ctp_subscribe_result(result, "SubscribeMarketData 同步返回非 0", false);
      }
    }
  }

  void query_instruments(const std::vector<std::string>& symbols) override {
    std::lock_guard<std::mutex> lock(mutex_);
    queried_ = symbols;
    query_calls_.fetch_add(1);
  }
  void disconnect() noexcept override { disconnect_calls_.fetch_add(1); }

  void emit_instrument(const CtpInstrument& instrument) {
    if (auto* events = events_.load()) events->on_ctp_rtn_instrument(instrument);
  }

  void emit_quote(const CtpDepthMarketData& data) {
    if (auto* events = events_.load()) events->on_ctp_rtn_depth_market_data(data);
  }

  void drop() {
    if (auto* events = events_.load()) events->on_ctp_front_disconnected(8);
  }

  void emit_request_error(int error_id, std::string_view message) {
    if (auto* events = events_.load()) events->on_ctp_request_error(error_id, message);
  }

  void emit_subscribe_result(int error_id, std::string_view message, bool confirmed) {
    if (auto* events = events_.load()) {
      events->on_ctp_subscribe_result(error_id, message, confirmed);
    }
  }

  // 模拟 SubscribeMarketData 同步返回非 0（未登录/流控）。
  void set_subscribe_send_result(int result) { subscribe_send_result_.store(result); }

  [[nodiscard]] int connect_calls() const { return connect_calls_.load(); }
  [[nodiscard]] int login_calls() const { return login_calls_.load(); }
  [[nodiscard]] int query_calls() const { return query_calls_.load(); }
  [[nodiscard]] int subscribe_calls() const { return subscribe_calls_.load(); }
  [[nodiscard]] std::vector<std::string> subscribed() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return subscribed_;
  }
  [[nodiscard]] std::vector<std::string> queried() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return queried_;
  }

 private:
  std::atomic<CtpMdEvents*> events_{nullptr};
  std::atomic<int> connect_calls_{0};
  std::atomic<int> login_calls_{0};
  std::atomic<int> query_calls_{0};
  std::atomic<int> subscribe_calls_{0};
  std::atomic<int> subscribe_send_result_{0};
  std::atomic<int> disconnect_calls_{0};
  mutable std::mutex mutex_;
  std::vector<std::string> subscribed_;
  std::vector<std::string> queried_;
};

class CountingSink final : public MarketDataSink {
 public:
  void on_state(FeedState state) noexcept override {
    last_state_.store(state);
    state_calls_.fetch_add(1);
  }
  void on_tick(const MarketTick&) noexcept override { ticks_.fetch_add(1); }
  void on_snapshot(const MarketSnapshot&) noexcept override { snapshots_.fetch_add(1); }

  [[nodiscard]] FeedState last_state() const { return last_state_.load(); }
  [[nodiscard]] std::uint64_t ticks() const { return ticks_.load(); }
  [[nodiscard]] std::uint64_t snapshots() const { return snapshots_.load(); }

 private:
  std::atomic<FeedState> last_state_{FeedState::Disconnected};
  std::atomic<std::uint64_t> state_calls_{0};
  std::atomic<std::uint64_t> ticks_{0};
  std::atomic<std::uint64_t> snapshots_{0};
};

template <class Predicate>
bool wait_until(Predicate predicate, std::chrono::milliseconds timeout = 2000ms) {
  const auto deadline = std::chrono::steady_clock::now() + timeout;
  while (std::chrono::steady_clock::now() < deadline) {
    if (predicate()) return true;
    std::this_thread::sleep_for(2ms);
  }
  return predicate();
}

bool wait_for_ticks(CtpFeed& feed, std::size_t count, std::vector<CtpTick>* out) {
  if (!wait_until([&] { return feed.ctp_tick_queue().size() >= count; })) return false;
  out->clear();
  for (std::size_t i = 0; i < count; ++i) {
    CtpTick tick;
    const auto status = feed.ctp_tick_queue().wait_pop_for(0ms, &tick);
    if (status != qft::market::BoundedQueue<CtpTick>::PopStatus::Value) return false;
    out->push_back(tick);
  }
  return true;
}

CtpDepthMarketData quote(std::string time, std::int64_t volume, std::int64_t open_interest) {
  CtpDepthMarketData data;
  data.symbol = "rb2601";
  data.action_day = "20261207";
  data.trading_day = "20261207";
  data.update_time = std::move(time);
  data.last_price = 3500.0;
  data.volume = volume;
  data.open_interest = open_interest;
  data.bid_price1 = 3499.0;
  data.ask_price1 = 3501.0;
  data.bid_volume1 = 12;
  data.ask_volume1 = 18;
  return data;
}

// MSVC 的 system_clock::duration 是 100ns，不能直接从 nanoseconds 构造。
std::chrono::system_clock::time_point wall_from_ns(std::int64_t ns) {
  return std::chrono::system_clock::time_point(
      std::chrono::duration_cast<std::chrono::system_clock::duration>(
          std::chrono::nanoseconds{ns}));
}

// ctp_session_time_ns 把日期时间当 UTC 编；中国墙钟需偏移 +08:00。
std::chrono::system_clock::time_point wall_tp(std::string_view day,
                                              std::string_view hhmmss) {
  const auto ns = qft::market_ctp::ctp_session_time_ns(day, hhmmss, 0).value() -
                  std::chrono::duration_cast<std::chrono::nanoseconds>(8h).count();
  return wall_from_ns(ns);
}

TEST(CtpFeedTest, CumulativeVolumeAndOpenInterestAreDifferenced) {
  auto adapter = std::make_unique<FakeAdapter>();
  auto* raw = adapter.get();
  CtpFeed feed(std::move(adapter), CtpLoginConfig{}, {"rb2601"}, 30, 20ms);
  CountingSink sink;
  feed.set_sink(&sink);
  ASSERT_TRUE(feed.start().has_value());
  ASSERT_TRUE(wait_until([&] {
    return feed.state() == FeedState::Subscribed && raw->subscribe_calls() == 1 &&
           raw->query_calls() >= 1;
  }));
  EXPECT_EQ(raw->subscribed(), std::vector<std::string>({"rb2601"}));
  EXPECT_EQ(raw->queried(), std::vector<std::string>({"rb2601"}));

  raw->emit_quote(quote("21:00:00", 100, 10));
  raw->emit_quote(quote("21:00:01", 150, 12));
  raw->emit_quote(quote("21:00:02", 180, 15));

  std::vector<CtpTick> ticks;
  ASSERT_TRUE(wait_for_ticks(feed, 3, &ticks));
  EXPECT_EQ(ticks[0].volume_delta, 0);
  EXPECT_EQ(ticks[1].volume_delta, 50);
  EXPECT_EQ(ticks[2].volume_delta, 30);
  EXPECT_EQ(ticks[0].open_interest_delta, 0);
  EXPECT_EQ(ticks[1].open_interest_delta, 2);
  EXPECT_EQ(ticks[2].open_interest_delta, 3);
  EXPECT_EQ(ticks[0].open_interest, 10);  // 水平值，不是差分
  EXPECT_EQ(ticks[2].open_interest, 15);
  EXPECT_EQ(ticks[0].base.bid_price_raw, 349'900'000'000LL);
  EXPECT_EQ(ticks[0].base.ask_price_raw, 350'100'000'000LL);
  EXPECT_EQ(ticks[1].last_price_raw, 350'000'000'000LL);
  EXPECT_EQ(ticks[1].turnover_delta, 350'000'000'000LL * 50);
  EXPECT_EQ(ticks[1].base.ts - ticks[0].base.ts, 1'000'000'000LL);
  EXPECT_EQ(feed.volume_resets(), 0u);
  EXPECT_EQ(feed.stats().decode_errors, 0u);
  EXPECT_LE(feed.stats().snapshots, feed.stats().msgs_total);
  EXPECT_EQ(feed.stats().msgs_total, 3u);
  feed.stop();
}

TEST(CtpFeedTest, NightSessionUsesActionDayForMonotonicTimestamp) {
  auto adapter = std::make_unique<FakeAdapter>();
  auto* raw = adapter.get();
  CtpFeed feed(std::move(adapter), CtpLoginConfig{}, {"rb2601"});
  ASSERT_TRUE(feed.start().has_value());
  ASSERT_TRUE(wait_until([&] { return feed.state() == FeedState::Subscribed; }));

  CtpInstrument instrument;
  instrument.symbol = "rb2601";
  instrument.exchange = "SHFE";
  instrument.name_gbk = std::string("\xC2\xDD\xCE\xC6\xB8\xD6") + "2601";
  raw->emit_instrument(instrument);
  ASSERT_TRUE(wait_until([&] { return feed.instrument_name("rb2601").has_value(); }));
  EXPECT_EQ(feed.instrument_name("rb2601").value(), "螺纹钢2601");

  // 周五夜盘 12-04 21:00 归属 TradingDay=12-07，但 ts 必须用自然日 ActionDay=12-04。
  auto night = quote("21:00:00", 100, 10);
  night.action_day = "20261204";
  night.trading_day = "20261207";
  raw->emit_quote(night);

  // 下周一 09:00 日盘：TradingDay 不变，ActionDay 变 12-07；时间轴必须继续前进。
  auto morning = quote("09:00:00", 150, 12);
  morning.action_day = "20261207";
  morning.trading_day = "20261207";
  raw->emit_quote(morning);

  std::vector<CtpTick> ticks;
  ASSERT_TRUE(wait_for_ticks(feed, 2, &ticks));
  EXPECT_EQ(ticks[0].trading_day, "20261207");
  EXPECT_EQ(ticks[1].trading_day, "20261207");
  EXPECT_EQ(ticks[0].base.ts,
            qft::market_ctp::ctp_session_time_ns("20261204", "21:00:00", 0).value());
  EXPECT_EQ(ticks[1].base.ts,
            qft::market_ctp::ctp_session_time_ns("20261207", "09:00:00", 0).value());
  EXPECT_GT(ticks[1].base.ts, ticks[0].base.ts);
  EXPECT_EQ(feed.stats().timestamp_regressions, 0u);
  EXPECT_EQ(ticks[0].instrument_name_utf8, "螺纹钢2601");
  feed.stop();
}

TEST(CtpFeedTest, OpenInterestDecreaseIsKeptAndNotCountedAsReset) {
  auto adapter = std::make_unique<FakeAdapter>();
  auto* raw = adapter.get();
  CtpFeed feed(std::move(adapter), CtpLoginConfig{}, {"rb2601"});
  ASSERT_TRUE(feed.start().has_value());
  ASSERT_TRUE(wait_until([&] { return feed.state() == FeedState::Subscribed; }));

  raw->emit_quote(quote("09:00:00", 100, 50));
  raw->emit_quote(quote("09:00:01", 110, 40));  // 减仓 10 手，合法业务数据
  std::vector<CtpTick> ticks;
  ASSERT_TRUE(wait_for_ticks(feed, 2, &ticks));
  EXPECT_EQ(ticks[1].volume_delta, 10);
  EXPECT_EQ(ticks[1].open_interest_delta, -10);
  EXPECT_EQ(feed.volume_resets(), 0u);
  feed.stop();
}

TEST(CtpFeedTest, DisconnectBackfillsInstrumentsAndResetsVolumeBaseline) {
  auto adapter = std::make_unique<FakeAdapter>();
  auto* raw = adapter.get();
  CtpFeed feed(std::move(adapter), CtpLoginConfig{}, {"rb2601"}, 30, 20ms);
  ASSERT_TRUE(feed.start().has_value());
  ASSERT_TRUE(wait_until([&] { return feed.state() == FeedState::Subscribed; }));

  CtpInstrument instrument;
  instrument.symbol = "rb2601";
  instrument.name_gbk = std::string("\xC2\xDD\xCE\xC6\xB8\xD6") + "2601";
  raw->emit_instrument(instrument);
  ASSERT_TRUE(wait_until([&] { return feed.instrument_name("rb2601").has_value(); }));

  raw->emit_quote(quote("21:00:00", 100, 10));
  std::vector<CtpTick> ticks;
  ASSERT_TRUE(wait_for_ticks(feed, 1, &ticks));

  raw->drop();
  // state 由回调原子量立刻可见，但合约表清理由 worker 完成；等两者都收敛再断言。
  ASSERT_TRUE(wait_until([&] {
    return feed.state() == FeedState::Disconnected &&
           !feed.instrument_name("rb2601").has_value();
  }));
  ASSERT_TRUE(wait_until([&] {
    return raw->connect_calls() >= 2 && feed.state() == FeedState::Subscribed;
  }));
  EXPECT_GE(feed.stats().reconnect_count, 1u);

  raw->emit_instrument(instrument);
  ASSERT_TRUE(wait_until([&] { return feed.instrument_name("rb2601").has_value(); }));
  raw->emit_quote(quote("21:01:00", 300, 40));
  raw->emit_quote(quote("21:01:01", 320, 43));
  ASSERT_TRUE(wait_for_ticks(feed, 2, &ticks));
  EXPECT_EQ(ticks[0].volume_delta, 0);   // 重连后首帧只重建基线
  EXPECT_EQ(ticks[1].volume_delta, 20);  // 不把旧累计量当成负成交
  EXPECT_EQ(feed.volume_resets(), 0u);
  feed.stop();
}

TEST(CtpSessionCalendarTest, ChineseFuturesBreaksAreIdle) {
  const qft::market_ctp::CtpSessionCalendar calendar;
  EXPECT_TRUE(calendar.is_active("20261207", "09:00:00"));
  EXPECT_TRUE(calendar.is_active("20261207", "21:00:00"));
  EXPECT_TRUE(calendar.is_active("20261207", "02:29:00"));  // 夜盘跨午夜
  EXPECT_TRUE(calendar.is_idle("20261207", "02:31:00"));
  EXPECT_TRUE(calendar.is_idle("20261207", "15:30:00"));
}

TEST(CtpSessionCalendarTest, LoadsSessionsFromM1CalendarTable) {
  const auto root = std::filesystem::temp_directory_path() / "qft-ctp-calendar-test";
  std::filesystem::remove_all(root);
  std::filesystem::create_directories(root);
  const auto csv = root / "calendars.csv";
  {
    std::ofstream out(csv, std::ios::trunc);
    out << "exchange,trade_date,is_trading_day,sessions_json,note\n"
        << "SHFE,2026-12-07,true,\"[[\"\"22:00\"\",\"\"23:00\"\"]]\",custom\n";
  }
  ASSERT_TRUE(qft::storage::import_reference_csv(qft::storage::ReferenceKind::calendars,
                                                 csv, root)
                  .has_value());
  const auto loaded = qft::market_ctp::CtpSessionCalendar::from_storage(root, "SHFE");
  ASSERT_TRUE(loaded.has_value());
  EXPECT_TRUE(loaded->is_active("20261207", "22:30:00"));
  EXPECT_TRUE(loaded->is_idle("20261207", "09:30:00"));
  std::filesystem::remove_all(root);
}

TEST(CtpFeedTest, NonTradingIdleDoesNotTriggerReconnect) {
  auto adapter = std::make_unique<FakeAdapter>();
  auto* raw = adapter.get();
  std::atomic<std::int64_t> wall_ns{
      std::chrono::duration_cast<std::chrono::nanoseconds>(
          wall_tp("20261207", "15:30:00").time_since_epoch())
          .count()};
  const qft::market_ctp::CtpWallClock clock = [&wall_ns] {
    return wall_from_ns(wall_ns.load());
  };
  CtpFeed feed(std::move(adapter), CtpLoginConfig{}, {"rb2601"}, 30, 20ms, 4096, {}, clock,
               120ms);
  ASSERT_TRUE(feed.start().has_value());
  ASSERT_TRUE(wait_until([&] { return feed.state() == FeedState::Subscribed; }));

  raw->emit_quote(quote("15:30:00", 100, 10));  // 日盘收盘后的正常静默
  ASSERT_TRUE(wait_until([&] { return feed.idle(); }));
  const auto before = feed.stats().reconnect_count;
  std::this_thread::sleep_for(200ms);
  EXPECT_EQ(feed.stats().reconnect_count, before);
  EXPECT_EQ(feed.state(), FeedState::Subscribed);

  // 回归：最后一条 tick 还是 15:30，但墙钟已经到 21:05 夜盘，必须重连。
  wall_ns.store(std::chrono::duration_cast<std::chrono::nanoseconds>(
                    wall_tp("20261207", "21:05:00").time_since_epoch())
                    .count());
  ASSERT_TRUE(wait_until([&] { return feed.stats().reconnect_count > before; }));
  EXPECT_FALSE(feed.idle());
  ASSERT_TRUE(wait_until([&] { return feed.state() == FeedState::Subscribed; }));
  feed.stop();
}

TEST(CtpFeedTest, RequestErrorsDoNotTriggerLoginFailureReconnect) {
  auto adapter = std::make_unique<FakeAdapter>();
  auto* raw = adapter.get();
  CtpFeed feed(std::move(adapter), CtpLoginConfig{}, {"rb2601"});
  ASSERT_TRUE(feed.start().has_value());
  ASSERT_TRUE(wait_until([&] { return feed.state() == FeedState::Subscribed; }));

  const auto before = feed.stats().reconnect_count;
  raw->emit_request_error(13, "ReqQryInstrument: no permission");
  ASSERT_TRUE(wait_until([&] { return feed.request_errors() == 1u; }));
  std::this_thread::sleep_for(120ms);
  EXPECT_EQ(feed.stats().reconnect_count, before);
  EXPECT_EQ(feed.state(), FeedState::Subscribed);
  EXPECT_EQ(feed.stats().decode_errors, 0u);
  feed.stop();
}

TEST(CtpFeedTest, OpenInterestLevelAndContractMultiplierAreKept) {
  auto adapter = std::make_unique<FakeAdapter>();
  auto* raw = adapter.get();
  CtpFeed feed(std::move(adapter), CtpLoginConfig{}, {"rb2601"});
  ASSERT_TRUE(feed.start().has_value());
  ASSERT_TRUE(wait_until([&] { return feed.state() == FeedState::Subscribed; }));

  CtpInstrument instrument;
  instrument.symbol = "rb2601";
  instrument.exchange = "SHFE";
  instrument.volume_multiple = 10;  // rb 合约乘数
  raw->emit_instrument(instrument);
  ASSERT_TRUE(wait_until([&] { return feed.instrument_name("rb2601").has_value(); }));

  raw->emit_quote(quote("09:00:00", 100, 50));
  raw->emit_quote(quote("09:00:01", 150, 40));  // 减仓 10 手
  std::vector<CtpTick> ticks;
  ASSERT_TRUE(wait_for_ticks(feed, 2, &ticks));
  EXPECT_EQ(ticks[1].volume_multiple, 10);
  EXPECT_EQ(ticks[1].open_interest, 40);
  EXPECT_EQ(ticks[1].open_interest_delta, -10);
  EXPECT_EQ(ticks[1].turnover_delta, 350'000'000'000LL * 50 * 10);
  EXPECT_EQ(feed.volume_resets(), 0u);
  feed.stop();
}

// 合约表可能晚于首批行情到达：首笔按 1 保守取值，回填后缓存必须更新，
// 且更新只发生在回填时，不在每笔 tick 上争 instrument_mutex_。
TEST(CtpFeedTest, CachedVolumeMultipleUpdatesWhenInstrumentArrivesLate) {
  auto adapter = std::make_unique<FakeAdapter>();
  auto* raw = adapter.get();
  CtpFeed feed(std::move(adapter), CtpLoginConfig{}, {"rb2601"});
  ASSERT_TRUE(feed.start().has_value());
  ASSERT_TRUE(wait_until([&] { return feed.state() == FeedState::Subscribed; }));

  raw->emit_quote(quote("09:00:00", 100, 100));
  raw->emit_quote(quote("09:00:01", 150, 100));
  std::vector<CtpTick> before;
  ASSERT_TRUE(wait_for_ticks(feed, 2, &before));
  EXPECT_EQ(before[1].volume_multiple, 1);
  EXPECT_EQ(before[1].turnover_delta, 350'000'000'000LL * 50);

  CtpInstrument instrument;
  instrument.symbol = "rb2601";
  instrument.exchange = "SHFE";
  instrument.volume_multiple = 10;
  raw->emit_instrument(instrument);
  ASSERT_TRUE(wait_until([&] { return feed.instrument_name("rb2601").has_value(); }));

  raw->emit_quote(quote("09:00:02", 210, 100));
  std::vector<CtpTick> after;
  ASSERT_TRUE(wait_for_ticks(feed, 1, &after));
  EXPECT_EQ(after[0].volume_multiple, 10);
  EXPECT_EQ(after[0].turnover_delta, 350'000'000'000LL * 60 * 10);
  feed.stop();
}

// 真实 CTP 深度行情自带累计成交额：差分它就是权威成交额，不能再拿
// 价格 × 手数 × 乘数重算（真实 MdApi 也没有 ReqQryInstrument 可查乘数）。
TEST(CtpFeedTest, TurnoverDeltaUsesExchangeTurnoverWhenAvailable) {
  auto adapter = std::make_unique<FakeAdapter>();
  auto* raw = adapter.get();
  CtpFeed feed(std::move(adapter), CtpLoginConfig{}, {"rb2601"});
  ASSERT_TRUE(feed.start().has_value());
  ASSERT_TRUE(wait_until([&] { return feed.state() == FeedState::Subscribed; }));

  auto first = quote("09:00:00", 100, 100);
  first.turnover = 350'000.0;
  auto second = quote("09:00:01", 150, 110);
  second.turnover = 525'700.0;  // 差分 175700 元
  raw->emit_quote(first);
  raw->emit_quote(second);

  std::vector<CtpTick> ticks;
  ASSERT_TRUE(wait_for_ticks(feed, 2, &ticks));
  EXPECT_EQ(ticks[1].turnover_delta, 17'570'000'000'000LL);
  EXPECT_EQ(feed.volume_resets(), 0u);
  feed.stop();
}

// 订阅诊断：柜台确认与拒绝必须分别计数，拒绝走 request_errors 通道，
// 且不触发重连风暴。这样才能区分"没权限/没这个合约"与"有权限但没行情"。
TEST(CtpFeedTest, SubscribeResponseCountsConfirmAndFailure) {
  auto adapter = std::make_unique<FakeAdapter>();
  auto* raw = adapter.get();
  CtpFeed feed(std::move(adapter), CtpLoginConfig{}, {"rb2601"});
  ASSERT_TRUE(feed.start().has_value());
  ASSERT_TRUE(wait_until([&] { return feed.state() == FeedState::Subscribed; }));

  const auto reconnects = feed.stats().reconnect_count;
  raw->emit_subscribe_result(0, "", true);   // 柜台确认
  raw->emit_subscribe_result(0, "", true);
  raw->emit_subscribe_result(26, "no permission", false);  // 柜台拒绝
  ASSERT_TRUE(wait_until([&] { return feed.subscribe_confirmed() == 2u; }));
  ASSERT_TRUE(wait_until([&] { return feed.subscribe_failures() == 1u; }));
  EXPECT_EQ(feed.request_errors(), 1u);
  std::this_thread::sleep_for(120ms);
  EXPECT_EQ(feed.stats().reconnect_count, reconnects);
  EXPECT_EQ(feed.state(), FeedState::Subscribed);
  feed.stop();
}

// SubscribeMarketData 同步返回非 0 时（未登录/流控），即使柜台从未应答，
// 也必须留下 subscribe_failures 证据，不能让 msgs=0 变成无因之谜。
TEST(CtpFeedTest, SubscribeSendFailureIsCountedWithoutRsp) {
  auto adapter = std::make_unique<FakeAdapter>();
  auto* raw = adapter.get();
  raw->set_subscribe_send_result(-1);  // 在 worker 首次 subscribe 之前设置
  CtpFeed feed(std::move(adapter), CtpLoginConfig{}, {"rb2601"});
  ASSERT_TRUE(feed.start().has_value());
  ASSERT_TRUE(wait_until([&] { return feed.state() == FeedState::Subscribed; }));
  ASSERT_TRUE(wait_until([&] { return feed.subscribe_failures() == 1u; }));
  EXPECT_EQ(feed.subscribe_confirmed(), 0u);
  EXPECT_EQ(feed.request_errors(), 1u);
  feed.stop();
}

}  // namespace
