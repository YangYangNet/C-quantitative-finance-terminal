#include <qft/engine/engine.hpp>
#include <qft/engine/report.hpp>

#include <gtest/gtest.h>

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <limits>
#include <sstream>
#include <string>
#include <vector>

namespace {

using qft::engine::BacktestClock;
using qft::engine::BacktestConfig;
using qft::engine::BacktestResult;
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

// 在指定 bar 收口时给出一次目标仓位，之后保持不变，用于精确断言成交时间。
class SignalOnceStrategy final : public qft::engine::Strategy {
 public:
  SignalOnceStrategy(TargetPosition target, std::size_t at_bar)
      : target_to_emit_(target), at_bar_(at_bar) {}
  void on_bar(const qft::storage::BarRow&, TargetPosition,
              BacktestClock&) override {
    if (seen_ + 1 == at_bar_) target_ = target_to_emit_;
    ++seen_;
  }
  [[nodiscard]] TargetPosition target() const noexcept override { return target_; }
  void reset() noexcept override {
    seen_ = 0;
    target_ = TargetPosition::Flat;
  }

 private:
  TargetPosition target_to_emit_ = TargetPosition::Flat;
  std::size_t at_bar_ = 1;
  std::size_t seen_ = 0;
  TargetPosition target_ = TargetPosition::Flat;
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

qft::storage::BarRow make_bar(std::int64_t ts, std::int64_t open, std::int64_t close) {
  auto bar = make_bar(ts, close);
  bar.open = open;
  return bar;
}

std::string read_file(const std::filesystem::path& path) {
  std::ifstream in(path, std::ios::binary);
  std::ostringstream os;
  os << in.rdbuf();
  return os.str();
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
  EXPECT_EQ(result.lookahead_violations, 0u);
  for (const auto& point : result.equity_curve) {
    EXPECT_GE(point.equity_raw, 0);
    EXPECT_GE(point.position_raw, 0);
  }
  EXPECT_GE(result.max_drawdown, 0.0);
  EXPECT_LE(result.max_drawdown, 1.0);
}

TEST(Engine, FillsAtNextBarOpenWithSlippageAndNeverAtSignalBar) {
  constexpr std::int64_t kScale = qft::core::Decimal::kScale;
  std::vector<qft::storage::BarRow> bars;
  bars.push_back(make_bar(1 * 60'000'000'000LL, 100 * kScale));
  bars.push_back(make_bar(2 * 60'000'000'000LL, 110 * kScale));
  bars.push_back(make_bar(3 * 60'000'000'000LL, 120 * kScale));
  VectorFeed feed(bars);
  SignalOnceStrategy strategy(TargetPosition::Long, 1);
  BacktestConfig config;
  config.initial_cash_raw = 1000 * kScale;
  config.slippage_bps = 10;  // 买 +10 bp

  const auto result = qft::engine::run_backtest(feed, strategy, config);
  ASSERT_EQ(result.trades.size(), 1u);
  const auto& trade = result.trades.front();
  EXPECT_EQ(trade.signal_bar, 1u);
  EXPECT_EQ(trade.fill_bar, 2u);
  EXPECT_EQ(trade.signal_ts, bars[0].ts);
  EXPECT_EQ(trade.ts, bars[1].ts);
  EXPECT_GT(trade.ts, trade.signal_ts);  // §8 防未来函数断言
  EXPECT_EQ(trade.price_raw, qft::engine::apply_slippage(bars[1].open, true, 10));
  EXPECT_GT(trade.slippage_raw, 0);
  EXPECT_EQ(result.equity_curve[0].position_raw, 0);  // 信号 bar 不成交
  EXPECT_GT(result.equity_curve[1].position_raw, 0);  // 下一根 open 成交
  EXPECT_EQ(result.lookahead_violations, 0u);
}

// 回归：价格 > 1000 元且带滑点时，撮合价必须接近 open*(1+bps/10000)，
// 不能因 mul_ratio 溢出变成 922.33720369、数量从 2 手暴涨到 216 手。
TEST(Engine, SlippageOnLargePriceUsesExactFixedPoint) {
  constexpr std::int64_t kScale = qft::core::Decimal::kScale;
  const std::int64_t open_price = qft::core::Decimal::parse("93796.35")->raw();
  const std::int64_t expected = qft::core::Decimal::parse("93815.10927")->raw();
  EXPECT_EQ(qft::engine::apply_slippage(open_price, true, 2), expected);
  EXPECT_EQ(qft::engine::apply_slippage(open_price, false, 2),
            qft::core::Decimal::parse("93777.59073")->raw());

  // 端到端：200000 元、2 bps 买入，数量应是 ~2 手而不是 ~216 手。
  std::vector<qft::storage::BarRow> bars;
  bars.push_back(make_bar(1 * 60'000'000'000LL, 90000 * kScale));
  bars.push_back(make_bar(2 * 60'000'000'000LL, open_price));
  bars.push_back(make_bar(3 * 60'000'000'000LL, open_price));
  VectorFeed feed(bars);
  SignalOnceStrategy strategy(TargetPosition::Long, 1);
  BacktestConfig config;
  config.initial_cash_raw = 200000 * kScale;
  config.slippage_bps = 2;
  config.fee_rate = 0.0005;
  const auto result = qft::engine::run_backtest(feed, strategy, config);
  ASSERT_EQ(result.trades.size(), 1u);
  const auto& trade = result.trades.front();
  EXPECT_EQ(trade.price_raw, expected);
  // 小数手：200000 元买 BTC，数量应在 2~3 枚之间（1e-8 定点），不再是整数 2 手。
  EXPECT_GT(trade.quantity_raw, 2 * qft::core::Decimal::kScale);
  EXPECT_LT(trade.quantity_raw, 3 * qft::core::Decimal::kScale);
  EXPECT_EQ(result.lookahead_violations, 0u);
}

TEST(Engine, FillCausalityCheckRejectsNonCausalTimestamps) {
  qft::engine::Fill fill;
  fill.signal_ts = 100;
  fill.fill_ts = 100;  // 同一 ts 不允许成交
  EXPECT_FALSE(qft::engine::fill_is_causal(fill));
  fill.fill_ts = 101;
  EXPECT_TRUE(qft::engine::fill_is_causal(fill));
}

// 未来函数必须有独立终止原因，不能塞进 ArithmeticSaturated（那是数值溢出）。
// 构造两根 ts 相同的 bar：信号在 bar1 收口产生，bar2 的 open 成交时 fill_ts == signal_ts。
TEST(Engine, LookaheadViolationHasSeparateEndReason) {
  std::vector<qft::storage::BarRow> bars;
  bars.push_back(make_bar(100, 100 * qft::core::Decimal::kScale));
  bars.push_back(make_bar(100, 110 * qft::core::Decimal::kScale));  // 与信号同 ts
  VectorFeed feed(bars);
  SignalOnceStrategy strategy(TargetPosition::Long, 1);
  BacktestConfig config;
  config.initial_cash_raw = 1000 * qft::core::Decimal::kScale;
  const auto result = qft::engine::run_backtest(feed, strategy, config);
  EXPECT_EQ(result.ended_reason, qft::engine::EndReason::LookaheadViolation);
  EXPECT_FALSE(result.arithmetic_saturated);  // 与定点溢出分开
  EXPECT_EQ(result.lookahead_violations, 1u);
  EXPECT_EQ(result.termination_bar, 2u);
  EXPECT_TRUE(result.trades.empty());  // 违规 fill 不记入成交
}

// 只在第 1 根发一次 Long，第 2 根起回 Flat，避免引擎因 target!=current 反复重挂。
class OneShotThenFlatStrategy final : public qft::engine::Strategy {
 public:
  void on_bar(const qft::storage::BarRow&, TargetPosition, BacktestClock&) override {
    ++seen_;
    target_ = seen_ == 1 ? TargetPosition::Long : TargetPosition::Flat;
  }
  [[nodiscard]] TargetPosition target() const noexcept override { return target_; }
  void reset() noexcept override {
    seen_ = 0;
    target_ = TargetPosition::Flat;
  }

 private:
  std::size_t seen_ = 0;
  TargetPosition target_ = TargetPosition::Flat;
};

// 挂单默认 GTC-1：下一根 open 价格非法时不撮合，撤销并归类为 invalid_price。
TEST(Engine, PendingOrderExpiresOnInvalidOpenPrice) {
  constexpr std::int64_t kScale = qft::core::Decimal::kScale;
  std::vector<qft::storage::BarRow> bars;
  bars.push_back(make_bar(1 * 60'000'000'000LL, 100 * kScale));
  bars.push_back(make_bar(2 * 60'000'000'000LL, 0, 100 * kScale));  // open<=0 脏数据
  bars.push_back(make_bar(3 * 60'000'000'000LL, 100 * kScale));
  bars.push_back(make_bar(4 * 60'000'000'000LL, 100 * kScale));
  VectorFeed feed(bars);
  SignalOnceStrategy strategy(TargetPosition::Long, 1);
  BacktestConfig config;
  config.initial_cash_raw = 1000 * kScale;
  const auto result = qft::engine::run_backtest(feed, strategy, config);
  EXPECT_EQ(result.expired_orders, 1u);
  EXPECT_EQ(result.expired_invalid_price, 1u);
  EXPECT_EQ(result.invalid_bars, 1u);
  EXPECT_EQ(result.pending_at_end, 0u);
  EXPECT_EQ(result.ended_reason, qft::engine::EndReason::EndOfFeed);
}

// 回归：整数手 sizing 时现金 50 元、价格 100 元会永远买不起 1 手，
// 每根 bar 都"提交→撤销"（旧版 525600 根刷出 498076 张）。小数手应能成交。
TEST(Engine, FractionalSizingKeepsTradingBelowOneUnitPrice) {
  constexpr std::int64_t kScale = qft::core::Decimal::kScale;
  std::vector<qft::storage::BarRow> bars;
  bars.push_back(make_bar(1 * 60'000'000'000LL, 100 * kScale));
  bars.push_back(make_bar(2 * 60'000'000'000LL, 100 * kScale));
  bars.push_back(make_bar(3 * 60'000'000'000LL, 110 * kScale));
  bars.push_back(make_bar(4 * 60'000'000'000LL, 110 * kScale));
  bars.push_back(make_bar(5 * 60'000'000'000LL, 120 * kScale));
  VectorFeed feed(bars);
  // 第 1 根收口做多，第 3 根收口平仓。
  class EnterExitStrategy final : public qft::engine::Strategy {
   public:
    void on_bar(const qft::storage::BarRow&, TargetPosition, BacktestClock&) override {
      ++seen_;
      if (seen_ == 1) target_ = TargetPosition::Long;
      else if (seen_ == 3) target_ = TargetPosition::Flat;
    }
    [[nodiscard]] TargetPosition target() const noexcept override { return target_; }
    void reset() noexcept override { seen_ = 0; target_ = TargetPosition::Flat; }
   private:
    std::size_t seen_ = 0;
    TargetPosition target_ = TargetPosition::Flat;
  } strategy;

  BacktestConfig config;
  config.initial_cash_raw = 50 * kScale;  // 买不起 1 枚 100 元的标的
  const auto result = qft::engine::run_backtest(feed, strategy, config);
  ASSERT_EQ(result.trades.size(), 2u);  // 一买一卖
  EXPECT_EQ(result.trades[0].buy, true);
  EXPECT_EQ(result.trades[1].buy, false);
  EXPECT_EQ(result.trades[0].quantity_raw, result.trades[1].quantity_raw);
  const double qty = static_cast<double>(result.trades[0].quantity_raw) /
                     static_cast<double>(kScale);
  EXPECT_NEAR(qty, 0.49, 0.01);  // 50*(1-1%) / 100 ≈ 0.495
  EXPECT_EQ(result.expired_orders, 0u);
  EXPECT_EQ(result.ended_reason, qft::engine::EndReason::EndOfFeed);
  EXPECT_GT(result.final_equity_raw, 50 * kScale);
}

// 资金耗尽必须是显式终态，不能每根 bar 空转；且 termination_bar == bars_processed。
TEST(Engine, InsufficientCashTerminatesExplicitly) {
  constexpr std::int64_t kScale = qft::core::Decimal::kScale;
  std::vector<qft::storage::BarRow> bars;
  for (std::size_t i = 1; i <= 5; ++i) {
    bars.push_back(make_bar(static_cast<std::int64_t>(i) * 60'000'000'000LL, 100 * kScale));
  }
  VectorFeed feed(bars);
  SignalOnceStrategy strategy(TargetPosition::Long, 1);
  BacktestConfig config;
  config.initial_cash_raw = 5 * kScale;  // 低于默认最低名义额 10 元
  const auto result = qft::engine::run_backtest(feed, strategy, config);
  EXPECT_EQ(result.ended_reason, qft::engine::EndReason::InsufficientCash);
  EXPECT_FALSE(result.arithmetic_saturated);
  EXPECT_EQ(result.termination_bar, 2u);
  EXPECT_EQ(result.bars_processed, 2u);
  EXPECT_EQ(result.equity_curve.size(), result.bars_processed);
  EXPECT_EQ(result.expired_insufficient_cash, 1u);
  EXPECT_TRUE(result.trades.empty());
  const auto metrics = qft::engine::compute_metrics(result, config.initial_cash_raw);
  EXPECT_FALSE(metrics.cagr_available);
  const auto path = std::filesystem::temp_directory_path() / "qft_metrics_insufficient.json";
  ASSERT_TRUE(qft::engine::write_metrics_json(metrics, path.string()));
  EXPECT_NE(read_file(path).find("insufficient_cash"), std::string::npos);
  std::filesystem::remove(path);
}

TEST(Engine, SlippageAndFeeAreReproducible) {
  constexpr std::int64_t kScale = qft::core::Decimal::kScale;
  std::vector<qft::storage::BarRow> bars;
  for (std::size_t i = 0; i < 6; ++i) {
    const std::int64_t price = (100 + static_cast<std::int64_t>(i) * 5) * kScale;
    bars.push_back(make_bar(static_cast<std::int64_t>(i + 1) * 60'000'000'000LL, price));
  }
  BacktestConfig config;
  config.initial_cash_raw = 1000 * kScale;
  config.fee_rate = 0.0005;
  config.slippage_bps = 5;

  VectorFeed feed_a(bars);
  SignalOnceStrategy strategy_a(TargetPosition::Long, 1);
  const auto a = qft::engine::run_backtest(feed_a, strategy_a, config);
  VectorFeed feed_b(bars);
  SignalOnceStrategy strategy_b(TargetPosition::Long, 1);
  const auto b = qft::engine::run_backtest(feed_b, strategy_b, config);

  ASSERT_EQ(a.trades.size(), b.trades.size());
  for (std::size_t i = 0; i < a.trades.size(); ++i) {
    EXPECT_EQ(a.trades[i].ts, b.trades[i].ts);
    EXPECT_EQ(a.trades[i].price_raw, b.trades[i].price_raw);
    EXPECT_EQ(a.trades[i].fee_raw, b.trades[i].fee_raw);
    EXPECT_EQ(a.trades[i].quantity_raw, b.trades[i].quantity_raw);
    EXPECT_EQ(a.trades[i].signal_ts, b.trades[i].signal_ts);
  }
  EXPECT_EQ(a.total_fee_raw, b.total_fee_raw);
  EXPECT_EQ(a.final_equity_raw, b.final_equity_raw);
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
  // 前 3 根平盘预热；第 4 根 110 触发金叉；第 5 根 open 仍为 110 买入，
  // 同根 close 暴涨到 6000 使市值超过 sat_limit(4.6e18)，必须显式终止。
  std::vector<qft::storage::BarRow> bars;
  for (std::size_t i = 0; i < 3; ++i) {
    bars.push_back(make_bar(static_cast<std::int64_t>(i + 1) * 60'000'000'000LL,
                            100 * kScale));
  }
  bars.push_back(make_bar(4 * 60'000'000'000LL, 110 * kScale));
  bars.push_back(make_bar(5 * 60'000'000'000LL, 110 * kScale, 6000 * kScale));
  bars.push_back(make_bar(6 * 60'000'000'000LL, 100 * kScale));
  bars.push_back(make_bar(7 * 60'000'000'000LL, 100 * kScale));
  bars.push_back(make_bar(8 * 60'000'000'000LL, 100 * kScale));

  VectorFeed feed(std::move(bars));
  MaCrossStrategy strategy(2, 3);
  BacktestConfig config;
  config.initial_cash_raw = 1'000'000'000 * kScale;  // 10 亿元
  const auto result = qft::engine::run_backtest(feed, strategy, config);
  EXPECT_EQ(result.ended_reason, qft::engine::EndReason::ArithmeticSaturated);
  EXPECT_TRUE(result.arithmetic_saturated);
  EXPECT_EQ(result.termination_bar, 5u);              // 第五根触顶
  EXPECT_LT(result.bars_processed, 8u);               // 提前终止，没有跑完 feed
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

TEST(Engine, SaturatedCagrIsNullWithReason) {
  BacktestResult result;
  result.initial_cash_raw = 1000 * qft::core::Decimal::kScale;
  result.final_equity_raw = 2000 * qft::core::Decimal::kScale;
  result.ended_reason = qft::engine::EndReason::ArithmeticSaturated;
  result.termination_bar = 42;
  result.equity_curve.push_back({0, result.initial_cash_raw, 0});
  result.equity_curve.push_back({400LL * 86400 * 1'000'000'000LL,
                                 result.final_equity_raw, 0});
  const auto metrics = qft::engine::compute_metrics(result, result.initial_cash_raw);
  EXPECT_FALSE(metrics.cagr_available);

  const auto path = std::filesystem::temp_directory_path() / "qft_metrics_saturated.json";
  ASSERT_TRUE(qft::engine::write_metrics_json(metrics, path.string()));
  const auto text = read_file(path);
  EXPECT_NE(text.find("\"cagr\": null"), std::string::npos);
  EXPECT_NE(text.find("cagr_note"), std::string::npos);
  std::filesystem::remove(path);
}

TEST(Engine, TradeCsvAndEquityHtmlContainRequiredColumnsAndBenchmark) {
  constexpr std::int64_t kScale = qft::core::Decimal::kScale;
  std::vector<qft::storage::BarRow> bars;
  for (std::size_t i = 0; i < 6; ++i) {
    const std::int64_t price = (100 + static_cast<std::int64_t>(i) * 5) * kScale;
    bars.push_back(make_bar(static_cast<std::int64_t>(i + 1) * 60'000'000'000LL, price));
  }
  VectorFeed feed(bars);
  SignalOnceStrategy strategy(TargetPosition::Long, 1);
  BacktestConfig config;
  config.initial_cash_raw = 1000 * kScale;
  config.fee_rate = 0.0005;
  config.slippage_bps = 5;
  const auto result = qft::engine::run_backtest(feed, strategy, config);

  const auto trades_path = std::filesystem::temp_directory_path() / "qft_trades.csv";
  ASSERT_TRUE(qft::engine::write_trades_csv(result, trades_path.string()));
  const auto csv = read_file(trades_path);
  EXPECT_NE(csv.find("signal_ts,fill_bar,fill_ts"), std::string::npos);
  EXPECT_NE(csv.find("buy"), std::string::npos);
  std::filesystem::remove(trades_path);

  const auto html_path = std::filesystem::temp_directory_path() / "qft_equity.html";
  ASSERT_TRUE(qft::engine::write_equity_html(result, html_path.string()));
  const auto html = read_file(html_path);
  EXPECT_NE(html.find("buy &amp; hold"), std::string::npos);
  EXPECT_NE(html.find("</svg>"), std::string::npos);
  EXPECT_NE(html.find("<polyline"), std::string::npos);
  std::filesystem::remove(html_path);
}

TEST(Engine, MonthlyReturnsChainFromInitialCashThenPreviousMonthEnd) {
  constexpr std::int64_t kScale = qft::core::Decimal::kScale;
  qft::engine::BacktestResult result;
  result.initial_cash_raw = 100 * kScale;
  // 2024-12-31T23:59Z, 2025-01-01T00:00Z, 2025-01-02T00:00Z,
  // 2025-02-01T00:00Z, 2025-02-02T00:00Z
  const std::int64_t ts[5] = {1735684740LL * 1'000'000'000LL, 1735689600LL * 1'000'000'000LL,
                              1735776000LL * 1'000'000'000LL, 1738368000LL * 1'000'000'000LL,
                              1738454400LL * 1'000'000'000LL};
  const std::int64_t equity[5] = {110, 110, 121, 121, 108};
  for (std::size_t i = 0; i < 5; ++i) {
    result.equity_curve.push_back({ts[i], equity[i] * kScale, 0});
  }

  const auto months = qft::engine::compute_monthly_returns(result, result.initial_cash_raw);
  ASSERT_EQ(months.size(), 3U);
  EXPECT_EQ(months[0].month, "2024-12");
  EXPECT_EQ(months[0].begin_equity_raw, 100 * kScale);  // 首月用初始资金
  EXPECT_EQ(months[0].end_equity_raw, 110 * kScale);
  EXPECT_NEAR(months[0].ret, 0.10, 1e-12);
  EXPECT_EQ(months[1].month, "2025-01");
  EXPECT_EQ(months[1].begin_equity_raw, 110 * kScale);  // 之后接上月月末
  EXPECT_NEAR(months[1].ret, 0.10, 1e-12);
  EXPECT_EQ(months[2].month, "2025-02");
  EXPECT_EQ(months[2].begin_equity_raw, 121 * kScale);
  EXPECT_LT(months[2].ret, 0.0);
  EXPECT_EQ(months[0].bars + months[1].bars + months[2].bars, result.equity_curve.size());
}

TEST(Engine, EquityHtmlRendersMonthlyReturnTable) {
  constexpr std::int64_t kScale = qft::core::Decimal::kScale;
  qft::engine::BacktestResult result;
  result.initial_cash_raw = 100 * kScale;
  result.equity_curve.push_back({1735689600LL * 1'000'000'000LL, 100 * kScale, 0});
  result.equity_curve.push_back({1735776000LL * 1'000'000'000LL, 110 * kScale, 0});
  result.equity_curve.push_back({1738368000LL * 1'000'000'000LL, 99 * kScale, 0});
  result.mark_prices = {100 * kScale, 100 * kScale, 100 * kScale};

  const auto path = std::filesystem::temp_directory_path() / "qft_monthly.html";
  ASSERT_TRUE(qft::engine::write_equity_html(result, path.string()));
  const auto html = read_file(path);
  EXPECT_NE(html.find("月度收益"), std::string::npos);
  EXPECT_NE(html.find("2025-01"), std::string::npos);
  EXPECT_NE(html.find("2025-02"), std::string::npos);
  EXPECT_NE(html.find("class=\"up\""), std::string::npos);
  EXPECT_NE(html.find("class=\"down\""), std::string::npos);
  std::filesystem::remove(path);
}

}  // namespace
