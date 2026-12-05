#include "live_feed_bridge.hpp"

#include <QDateTime>
#include <QMetaType>
#include <QString>
#include <QTimer>
#include <QTimeZone>

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <utility>

namespace {

// 30Hz 与端口的快照频率对齐；一帧最多处理 4096 tick，防止极端行情把 UI 卡住。
constexpr int kDrainIntervalMs = 1000 / 30;
constexpr int kMaxTicksPerFrame = 4096;

using PopStatus = qft::market::BoundedQueue<qft::market::MarketTick>::PopStatus;

}  // namespace

LiveFeedBridge::LiveFeedBridge(std::unique_ptr<qft::market::MarketDataPort> port, QObject* parent)
    : QObject(parent),
      port_(std::move(port)),
      ticks_(65536),
      aggregator_(std::chrono::minutes{1}),
      drain_timer_(new QTimer(this)) {
  qRegisterMetaType<qft::storage::BarRow>("qft::storage::BarRow");
  port_->set_sink(this);
  drain_timer_->setTimerType(Qt::PreciseTimer);
  connect(drain_timer_, &QTimer::timeout, this, &LiveFeedBridge::drain_once);
  // sink 回调来自 IO 线程，auto connection 会自动排到 UI 线程执行 handle_state。
  connect(this, &LiveFeedBridge::stateChanged, this, &LiveFeedBridge::handle_state);
}

LiveFeedBridge::~LiveFeedBridge() { stop(); }

qft::core::Result<void> LiveFeedBridge::start() {
  if (running_) return qft::core::Result<void>::ok();
  auto started = port_->start();
  if (!started) return started;
  running_ = true;
  drain_timer_->start(kDrainIntervalMs);
  return started;
}

void LiveFeedBridge::stop() noexcept {
  if (!running_) return;
  running_ = false;
  drain_timer_->stop();
  port_->stop();
  // 收口：队列里已到达的 tick 先聚合，再把未满周期的末根吐出去。
  drain_once();
  if (auto last = aggregator_.finish()) {
    Q_EMIT barUpdated(*last);
  }
}

void LiveFeedBridge::on_state(qft::market::FeedState state) noexcept {
  Q_EMIT stateChanged(static_cast<int>(state));
}

void LiveFeedBridge::on_tick(const qft::market::MarketTick& tick) noexcept {
  // IO 线程只入队。聚合器与 Qt 对象都属于 UI 线程，这里绝不碰。
  (void)ticks_.try_push(tick);
}

void LiveFeedBridge::on_snapshot(const qft::market::MarketSnapshot& snap) noexcept {
  // snap.ts 是交易所事件时间（kline 流用 E，不是开盘时间 t）。
  const qint64 now = wall_now_ns();
  const qint64 raw = snap.ts > 0 ? std::max<qint64>(0, now - snap.ts) : 0;
  latency_raw_ns_.store(raw, std::memory_order_relaxed);
  // 稳态最小值近似本机时钟偏差：直接显示 raw 会得到"均值≈p99≈1.4s"的假象。
  // 减去基线后显示的是抖动；基线只降不升，避免单次尖峰把后续读数全压成 0。
  qint64 offset = clock_offset_ns_.load(std::memory_order_relaxed);
  if (offset == 0 || raw < offset) {
    clock_offset_ns_.compare_exchange_strong(offset, raw, std::memory_order_relaxed);
    offset = clock_offset_ns_.load(std::memory_order_relaxed);
  }
  latency_ns_.store(std::max<qint64>(0, raw - offset), std::memory_order_relaxed);
}

void LiveFeedBridge::drain_once() {
  qft::market::MarketTick tick;
  bool had_tick = false;
  for (int i = 0; i < kMaxTicksPerFrame; ++i) {
    if (ticks_.wait_pop_for(std::chrono::milliseconds{0}, &tick) != PopStatus::Value) break;
    had_tick = true;
    if (auto closed = aggregator_.feed(tick)) {
      Q_EMIT barUpdated(*closed);
    }
  }
  if (!had_tick) return;
  // 正在形成的末根也要推给图：否则一分钟之内图是静止的。
  if (auto forming = aggregator_.current()) {
    Q_EMIT barUpdated(*forming);
  }
}

qint64 LiveFeedBridge::wall_now_ns() noexcept {
  return static_cast<qint64>(std::chrono::duration_cast<std::chrono::nanoseconds>(
                                 std::chrono::system_clock::now().time_since_epoch())
                                 .count());
}

qint64 LiveFeedBridge::last_data_ns() const noexcept {
  const auto stats = port_->stats();
  return stats.last_msg_ts > 0 ? static_cast<qint64>(stats.last_msg_ts) : wall_now_ns();
}

void LiveFeedBridge::handle_state(int state) {
  const auto next = static_cast<qft::market::FeedState>(state);
  const bool now_healthy = next == qft::market::FeedState::Connected ||
                           next == qft::market::FeedState::Subscribed;
  if (now_healthy == healthy_) return;

  if (!now_healthy) {
    // 从最后一条有效行情开始记缺口，而不是从掉线被发现的时刻开始。
    gap_start_ns_ = ever_healthy_ ? last_data_ns() : 0;
    healthy_ = false;
    return;
  }

  healthy_ = true;
  if (!ever_healthy_) {
    ever_healthy_ = true;  // 首次连上不是"缺口"
    gap_start_ns_ = 0;
    return;
  }
  const qint64 end = wall_now_ns();
  if (gap_start_ns_ > 0 && end > gap_start_ns_) {
    record_gap(gap_start_ns_, end);
    ++gap_count_;
    Q_EMIT gapAdded(gap_start_ns_, end);
  }
  gap_start_ns_ = 0;
}

void LiveFeedBridge::record_gap(qint64 start_ns, qint64 end_ns) {
  if (gap_log_dir_.empty()) return;
  std::error_code ec;
  std::filesystem::create_directories(gap_log_dir_, ec);
  if (ec) {
    last_error_ = QStringLiteral("缺口目录不可写：%1").arg(QString::fromStdString(ec.message()));
    Q_EMIT errorOccurred(last_error_);
    return;
  }
  const auto day =
      QDateTime::fromMSecsSinceEpoch(end_ns / 1000000, QTimeZone::UTC)
          .toString(QStringLiteral("yyyy-MM-dd"));
  const auto path = gap_log_dir_ / (day.toStdString() + ".jsonl");
  std::ofstream out(path, std::ios::app);
  if (!out) {
    last_error_ = QStringLiteral("缺口记录写入失败：%1").arg(QString::fromStdString(path.string()));
    Q_EMIT errorOccurred(last_error_);
    return;
  }
  out << "{\"instrument\":\"" << symbol_.toStdString() << "\",\"start_ts\":" << start_ns
      << ",\"end_ts\":" << end_ns
      << ",\"reason\":\"feed stale/reconnect\",\"estimated\":true}\n";
}
