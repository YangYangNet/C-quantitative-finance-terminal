#include <qft/engine/engine.hpp>

#include <gtest/gtest.h>

#include <cstddef>
#include <cstdint>
#include <vector>

namespace {

using qft::engine::BacktestClock;
using qft::engine::BacktestConfig;
using qft::engine::MaCrossStrategy;
using qft::engine::TargetPosition;

// 测试用内存 Feed：只需满足 bool next(BarRow&)。
class VectorFeed {
 public:
  explicit VectorFeed(std::vector<qft::storage::BarRow> bars) : bars_(std::move(bars)) {}
  bool next(qft::storage::BarRow& out) {
    if (cursor_ >= bars_.size()) return false;
    out = bars_[cursor_++];
    return true;
  }

 private:
  std::vector<qft::storage::BarRow> bars_;
  std::size_t cursor_ = 0;
};

qft::storage::BarRow make_bar(std::int64_t ts, std::int64_t price) {
  qft::storage::BarRow bar;
  bar.ts = ts;
  bar.close_ts = ts;
  bar.open = price;
  bar.high = price;
  bar.low = price;
  bar.close = price;
  bar.volume = 1;
  return bar;
}

TEST(Engine, ClockIsMonotonicAndResettable) {
  BacktestClock clock;
  EXPECT_EQ(clock.now(), 0);
  clock.advance(100);
  clock.advance(50);  // 回退被忽略
  EXPECT_EQ(clock.now(), 100);
  clock.reset();
  EXPECT_EQ(clock.now(), 0);
}

TEST(Engine, MaCrossEntersLongOnGoldenCrossAndExitsOnDeathCross) {
  MaCrossStrategy strategy(2, 3);
  // 前 3 根：预热；随后快速上涨触发金叉，再下跌触发死叉。
  const std::vector<std::int64_t> prices = {100, 100, 100, 110, 130, 120, 100, 90, 80};
  std::vector<qft::storage::BarRow> bars;
  for (std::size_t i = 0; i < prices.size(); ++i) {
    bars.push_back(make_bar(static_cast<std::int64_t>(i) * 60'000'000'000LL, prices[i]));
  }
  BacktestClock clock;
  TargetPosition current = TargetPosition::Flat;
  bool saw_long = false;
  bool saw_flat_after_long = false;
  for (const auto& bar : bars) {
    strategy.on_bar(bar, current, clock);
    const auto target = strategy.target();
    if (target == TargetPosition::Long) {
      saw_long = true;
      current = TargetPosition::Long;
    } else if (saw_long && target == TargetPosition::Flat) {
      saw_flat_after_long = true;
    }
  }
  EXPECT_TRUE(saw_long);
  EXPECT_TRUE(saw_flat_after_long);
}

TEST(Engine, MaCrossWarmupKeepsFlat) {
  MaCrossStrategy strategy(5, 20);
  BacktestClock clock;
  for (std::size_t i = 0; i < 19; ++i) {
    strategy.on_bar(make_bar(static_cast<std::int64_t>(i) * 60'000'000'000LL, 100 + i),
                    TargetPosition::Flat, clock);
  }
  EXPECT_EQ(strategy.target(), TargetPosition::Flat);
  EXPECT_EQ(strategy.bars_seen(), 19u);
}

TEST(Engine, BacktestProducesEquityCurveAndRespectsCash) {
  // 20 根上涨 + 20 根下跌：金叉买入、死叉卖出，权益不应为负。
  std::vector<qft::storage::BarRow> bars;
  std::int64_t price = 100'000'000;  // 1 元（1e-8 定点）
  for (std::size_t i = 0; i < 40; ++i) {
    if (i < 20) price += 1'000'000;  // 涨到 3 元
    else price -= 1'000'000;
    bars.push_back(make_bar(static_cast<std::int64_t>(i) * 60'000'000'000LL, price));
  }
  VectorFeed feed(std::move(bars));
  MaCrossStrategy strategy(3, 8);
  BacktestConfig config;
  config.initial_cash_raw = qft::core::saturated_mul(1000, qft::core::Decimal::kScale);  // 1000 元
  const auto result = qft::engine::run_backtest(feed, strategy, config);

  EXPECT_EQ(result.bars_processed, 40u);
  EXPECT_EQ(result.equity_curve.size(), 40u);
  EXPECT_FALSE(result.trades.empty());
  EXPECT_GT(result.final_equity_raw, 0);
  for (const auto& point : result.equity_curve) {
    EXPECT_GE(point.equity_raw, 0);
    EXPECT_GE(point.position, 0);
  }
  EXPECT_GE(result.max_drawdown, 0.0);
  EXPECT_LE(result.max_drawdown, 1.0);
}

TEST(Engine, EmptyFeedReturnsInitialCash) {
  VectorFeed feed({});
  MaCrossStrategy strategy(5, 20);
  BacktestConfig config;
  config.initial_cash_raw = qft::core::Decimal::kScale;
  const auto result = qft::engine::run_backtest(feed, strategy, config);
  EXPECT_EQ(result.bars_processed, 0u);
  EXPECT_EQ(result.final_equity_raw, config.initial_cash_raw);
  EXPECT_TRUE(result.trades.empty());
}

}  // namespace
