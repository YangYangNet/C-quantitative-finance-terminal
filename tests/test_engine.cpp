#include <qft/engine/engine.hpp>
#include <qft/engine/report.hpp>

#include <gtest/gtest.h>

#include <cstddef>
#include <cstdint>
#include <limits>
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

// 饱和必须显式终止：记录原因与位置，且 equity 点数与计数一致，
// 不再出现"静默 continue 到 feed 末尾、输出像正常结束"的假象。
TEST(Engine, SaturationTerminatesExplicitlyWithReasonAndPosition) {
  constexpr std::int64_t kScale = qft::core::Decimal::kScale;
  // 前三根平盘预热，第四根上涨触发金叉买入（约 909 万份），第五根价格暴涨
  // 到 6000 元使持仓市值 ~5.45e18 超过 sat_limit(4.6e18)，必须在第五根显式
  // 终止，而不是静默 continue 跑完 8 根。
  const std::vector<std::int64_t> prices = {100 * kScale, 100 * kScale, 100 * kScale,
                                            110 * kScale, 6000 * kScale,
                                            100 * kScale, 100 * kScale, 100 * kScale};
  std::vector<qft::storage::BarRow> bars;
  for (std::size_t i = 0; i < prices.size(); ++i) {
    bars.push_back(make_bar(static_cast<std::int64_t>(i + 1) * 60'000'000'000LL, prices[i]));
  }
  VectorFeed feed(std::move(bars));
  MaCrossStrategy strategy(2, 3);
  BacktestConfig config;
  config.initial_cash_raw = 1'000'000'000 * kScale;  // 10 亿元
  const auto result = qft::engine::run_backtest(feed, strategy, config);
  EXPECT_EQ(result.ended_reason, qft::engine::EndReason::ArithmeticSaturated);
  EXPECT_TRUE(result.arithmetic_saturated);
  EXPECT_EQ(result.termination_bar, 5u);              // 第五根触顶
  EXPECT_LT(result.bars_processed, prices.size());    // 提前终止，没有跑完 feed
  EXPECT_EQ(result.bars_processed, result.equity_curve.size());
  EXPECT_EQ(result.termination_bar, result.bars_processed);
  EXPECT_EQ(result.termination_ts, result.equity_curve.back().ts);
}

TEST(Engine, InvalidPriceBarsAreCountedButStillProduceEquity) {
  std::vector<qft::storage::BarRow> bars;
  bars.push_back(make_bar(1 * 60'000'000'000LL, 100 * qft::core::Decimal::kScale));
  auto bad = make_bar(2 * 60'000'000'000LL, 0);
  bars.push_back(bad);
  bars.push_back(make_bar(3 * 60'000'000'000LL, 110 * qft::core::Decimal::kScale));
  VectorFeed feed(std::move(bars));
  MaCrossStrategy strategy(2, 3);
  BacktestConfig config;
  config.initial_cash_raw = 1000 * qft::core::Decimal::kScale;
  const auto result = qft::engine::run_backtest(feed, strategy, config);
  EXPECT_EQ(result.bars_processed, 3u);
  EXPECT_EQ(result.equity_curve.size(), 3u);
  EXPECT_EQ(result.invalid_bars, 1u);
  EXPECT_EQ(result.ended_reason, qft::engine::EndReason::EndOfFeed);
}

TEST(Engine, MetricsAreConsistentWithEquityCurve) {
  std::vector<qft::storage::BarRow> bars;
  std::int64_t price = 100'000'000;
  for (std::size_t i = 0; i < 40; ++i) {
    if (i < 20) price += 1'000'000;
    else price -= 1'000'000;
    bars.push_back(make_bar(static_cast<std::int64_t>(i) * 60'000'000'000LL, price));
  }
  VectorFeed feed(std::move(bars));
  MaCrossStrategy strategy(3, 8);
  BacktestConfig config;
  config.initial_cash_raw = 1000 * qft::core::Decimal::kScale;
  config.fee_rate = 0.0005;
  const auto result = qft::engine::run_backtest(feed, strategy, config);
  const auto metrics = qft::engine::compute_metrics(result, config.initial_cash_raw);

  EXPECT_EQ(metrics.final_equity_raw, result.final_equity_raw);
  EXPECT_EQ(metrics.bars_processed, result.bars_processed);
  EXPECT_DOUBLE_EQ(metrics.total_return,
                   static_cast<double>(result.final_equity_raw) /
                           static_cast<double>(config.initial_cash_raw) - 1.0);
  EXPECT_GE(metrics.max_drawdown, 0.0);
  EXPECT_LE(metrics.win_rate, 1.0);
  EXPECT_GE(metrics.fee_ratio, 0.0);  // 有手续费且成交，费用占比为正
}

}  // namespace
