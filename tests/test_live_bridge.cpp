#include "live_feed_bridge.hpp"

#include <qft/core/result.hpp>
#include <qft/market/bar_aggregator.hpp>
#include <qft/market/market_data_port.hpp>

#include <QCoreApplication>
#include <QDateTime>
#include <QTimeZone>

#include <gtest/gtest.h>

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace {

// gtest_main 提供 main()，QCoreApplication 只能有一个实例，用静态局部延后构造。
QCoreApplication* test_app() {
  static int argc = 1;
  static char arg0[] = "qft_live_bridge_tests";
  static char* argv[] = {arg0, nullptr};
  static QCoreApplication app(argc, argv);
  return &app;
}

// 假端口：直接把 sink 回调当 UI 线程同步事件发出（真实端口在 IO 线程，
// 由 Qt 的 queued connection 排到 UI 线程；这里只验证 UI 侧逻辑）。
class FakePort final : public qft::market::MarketDataPort {
 public:
  qft::core::Result<void> start() override {
    state_ = qft::market::FeedState::Subscribed;
    if (sink_) sink_->on_state(state_);
    return qft::core::Result<void>::ok();
  }
  void stop() noexcept override { state_ = qft::market::FeedState::Disconnected; }
  qft::core::Result<void> subscribe(const std::string&) override {
    return qft::core::Result<void>::ok();
  }
  void unsubscribe(const std::string&) override {}
  void set_sink(qft::market::MarketDataSink* sink) override { sink_ = sink; }
  [[nodiscard]] qft::market::FeedState state() const noexcept override { return state_; }
  [[nodiscard]] qft::market::FeedStats stats() const noexcept override { return stats_; }
  [[nodiscard]] qft::market::MarketSnapshot snapshot() const noexcept override { return {}; }

  void fire(const qft::market::MarketTick& tick) {
    stats_.last_msg_ts = tick.ts;
    if (sink_) sink_->on_tick(tick);
  }
  void fire(qft::market::FeedState state) {
    state_ = state;
    if (sink_) sink_->on_state(state);
  }
  void fire(const qft::market::MarketSnapshot& snap) {
    if (sink_) sink_->on_snapshot(snap);
  }

 private:
  qft::market::MarketDataSink* sink_ = nullptr;
  qft::market::FeedState state_ = qft::market::FeedState::Disconnected;
  qft::market::FeedStats stats_;
};

qft::market::MarketTick tick_at(std::int64_t ts, std::int64_t bid, std::int64_t ask,
                                std::int64_t qty = 1) {
  qft::market::MarketTick tick;
  tick.ts = ts;
  tick.symbol = "BTCUSDT";
  tick.bid_price_raw = bid;
  tick.ask_price_raw = ask;
  tick.bid_qty_raw = qty;
  tick.ask_qty_raw = qty;
  return tick;
}

TEST(LiveBridge, DrainsTicksAndPushesFormingBarToUi) {
  ASSERT_NE(test_app(), nullptr);
  auto port = std::make_unique<FakePort>();
  auto* raw = port.get();
  LiveFeedBridge bridge(std::move(port));
  bridge.set_symbol("BTCUSDT");
  ASSERT_TRUE(bridge.start());

  std::vector<qft::storage::BarRow> bars;
  QObject::connect(&bridge, &LiveFeedBridge::barUpdated, &bridge,
                   [&](const qft::storage::BarRow& bar) { bars.push_back(bar); });

  const std::int64_t base = 1'736'889'600'000'000'000LL;
  raw->fire(tick_at(base, 99, 101, 1));
  raw->fire(tick_at(base + 10'000'000'000LL, 103, 105, 2));
  bridge.drain_once();
  // 未换桶：只有正在形成的那根，close/high 已跟随最新 tick。
  ASSERT_EQ(bars.size(), 1U);
  EXPECT_EQ(bars.front().ts, base);
  EXPECT_EQ(bars.front().open, 100);
  EXPECT_EQ(bars.front().high, 104);
  EXPECT_EQ(bars.front().close, 104);
  EXPECT_EQ(bars.front().volume, 6);

  raw->fire(tick_at(base + 60'000'000'000LL, 199, 201, 1));
  bridge.drain_once();
  // 换桶：先吐闭合根（ts 仍是上一分钟），再吐新桶的 forming 根。
  // 对应 CandleWidget：同 ts 替换末根，新 ts 追加。
  ASSERT_EQ(bars.size(), 3U);
  EXPECT_EQ(bars[1].ts, base);
  EXPECT_EQ(bars[1].close, 104);
  EXPECT_EQ(bars[2].ts, base + 60'000'000'000LL);
  EXPECT_EQ(bars[2].close, 200);
  bridge.stop();
}

TEST(LiveBridge, DetectsGapOnRecoveryAndWritesJsonl) {
  ASSERT_NE(test_app(), nullptr);
  const auto dir = std::filesystem::temp_directory_path() / "qft_live_bridge_gaps";
  std::error_code ec;
  std::filesystem::remove_all(dir, ec);

  auto port = std::make_unique<FakePort>();
  auto* raw = port.get();
  LiveFeedBridge bridge(std::move(port));
  bridge.set_symbol("BTCUSDT");
  bridge.set_gap_log_dir(dir);
  std::vector<std::pair<qint64, qint64>> gaps;
  QObject::connect(&bridge, &LiveFeedBridge::gapAdded, &bridge,
                   [&](qint64 start, qint64 end) { gaps.emplace_back(start, end); });

  ASSERT_TRUE(bridge.start());  // 首次 Subscribed 不算缺口
  EXPECT_EQ(gaps.size(), 0U);

  const std::int64_t base = 1'736'889'600'000'000'000LL;
  raw->fire(tick_at(base, 99, 101));
  bridge.drain_once();
  raw->fire(qft::market::FeedState::Stale);
  raw->fire(qft::market::FeedState::Subscribed);
  ASSERT_EQ(gaps.size(), 1U);
  // 缺口起点应是最后一条有效行情时刻，而不是"发现掉线"的时刻。
  EXPECT_EQ(gaps.front().first, base);
  EXPECT_GT(gaps.front().second, gaps.front().first);
  EXPECT_EQ(bridge.gap_count(), 1U);

  const auto day = QDateTime::fromMSecsSinceEpoch(gaps.front().second / 1000000, QTimeZone::UTC)
                       .toString(QStringLiteral("yyyy-MM-dd"))
                       .toStdString();
  const auto log = dir / (day + ".jsonl");
  std::ifstream in(log);
  ASSERT_TRUE(in.good()) << "缺口应落盘到 data/gaps/<source>/<date>.jsonl";
  std::string line;
  ASSERT_TRUE(static_cast<bool>(std::getline(in, line)));
  EXPECT_NE(line.find("\"instrument\":\"BTCUSDT\""), std::string::npos);
  EXPECT_NE(line.find("\"estimated\":true"), std::string::npos);

  // 连续 Stale 只能产生一个缺口；恢复后再次掉线才算第二个。
  raw->fire(qft::market::FeedState::Stale);
  raw->fire(qft::market::FeedState::Failed);
  raw->fire(qft::market::FeedState::Subscribed);
  EXPECT_EQ(gaps.size(), 2U);
  EXPECT_EQ(bridge.gap_count(), 2U);
  bridge.stop();
  std::filesystem::remove_all(dir, ec);
}

TEST(LiveBridge, SnapshotDrivesEndToEndLatency) {
  ASSERT_NE(test_app(), nullptr);
  auto port = std::make_unique<FakePort>();
  auto* raw = port.get();
  LiveFeedBridge bridge(std::move(port));
  ASSERT_TRUE(bridge.start());

  const auto now_ns = std::chrono::duration_cast<std::chrono::nanoseconds>(
                          std::chrono::system_clock::now().time_since_epoch())
                          .count();
  qft::market::MarketSnapshot snap;
  snap.ts = now_ns - 50'000'000;  // 50ms 前
  snap.symbol = "BTCUSDT";
  raw->fire(snap);
  EXPECT_NEAR(bridge.raw_latency_ms(), 50.0, 5.0);
  // 首次观测作为本机时钟偏差基线，校准后显示的是相对抖动而不是绝对延迟。
  EXPECT_NEAR(bridge.latency_ms(), 0.0, 5.0);

  // 基线只降不升：80ms 的原始值显示为 80-50=30ms。
  snap.ts = now_ns - 80'000'000;
  raw->fire(snap);
  EXPECT_NEAR(bridge.latency_ms(), 30.0, 5.0);

  // 交易所时钟偶尔领先本机；延迟不能为负，否则状态栏会闪出 -xx ms。
  snap.ts = now_ns + 10'000'000'000LL;
  raw->fire(snap);
  EXPECT_DOUBLE_EQ(bridge.latency_ms(), 0.0);
  bridge.stop();
}

TEST(LiveBridge, CountsDropsFromBothPortAndBridgeQueues) {
  ASSERT_NE(test_app(), nullptr);
  auto port = std::make_unique<FakePort>();
  auto* raw = port.get();
  LiveFeedBridge bridge(std::move(port));
  ASSERT_TRUE(bridge.start());

  // 端口侧统计不通过 sink 暴露，这里只验证桥接队列侧会计入总数。
  const auto before = bridge.dropped_ticks();
  for (int i = 0; i < 70000; ++i) {  // 超过 65536 容量，必然有丢弃
    raw->fire(tick_at(1'736'889'600'000'000'000LL + i, 100, 101));
  }
  EXPECT_GT(bridge.dropped_ticks(), before);
  bridge.stop();
}

}  // namespace
