#include <gtest/gtest.h>

#include <cstdint>
#include <map>
#include <stdexcept>
#include <string>
#include <vector>

#include "qft/strategy/ma_cross.hpp"
#include "qft/strategy/sandbox.hpp"

using namespace qft;

namespace {

constexpr std::int64_t kMinuteNs = 60'000'000'000LL;

core::Price price_of(double v) {
  const auto text = std::to_string(v);
  return core::Price{core::Decimal::parse(text).value()};
}

core::Timestamp base_ts() {
  return market::parse_cst_timestamp("20261231093000").value();
}

market::Quote quote_at(std::size_t idx, double px) {
  market::Quote q;
  q.ts = base_ts() + static_cast<core::Timestamp>(idx) * kMinuteNs;
  q.symbol = "sh600519";
  q.last = price_of(px);
  q.prev_close = q.last;
  q.open = q.last;
  q.high = q.last;
  q.low = q.last;
  q.volume_lots = 1000;
  q.turnover = core::money_from_raw(0);
  return q;
}

// 一段先跌、再涨、再跌的确定性价格序列，保证出现金叉与死叉。
std::vector<market::Quote> series() {
  std::vector<market::Quote> out;
  for (std::size_t i = 0; i < 65; ++i) {
    double px = 0.0;
    if (i <= 24) {
      px = 110.0 - 0.4 * static_cast<double>(i);
    } else if (i <= 44) {
      px = 100.4 + 1.0 * static_cast<double>(i - 24);
    } else {
      px = 120.4 - 1.0 * static_cast<double>(i - 44);
    }
    out.push_back(quote_at(i, px));
  }
  return out;
}

strategy::ParamSet params(const std::map<std::string, std::string>& raw) {
  strategy::MaCrossStrategy proto;
  auto res = proto.schema().validate(raw);
  EXPECT_TRUE(res.has_value()) << res.error().message;
  return res.value();
}

strategy::RunConfig config(const char* cash) {
  strategy::RunConfig cfg;
  cfg.initial_cash = core::Money{core::Decimal::parse(cash).value()};
  cfg.assumptions.slippage_bps = 2;
  cfg.assumptions.fee_bps = 3;
  cfg.timeframe = market::Timeframe::m1;
  return cfg;
}

strategy::RunResult run_all(const std::vector<market::Quote>& quotes,
                            const std::map<std::string, std::string>& raw_params) {
  strategy::MaCrossStrategy strat;
  strategy::SandboxRunner runner(config("10000000.00"), strat, params(raw_params));
  EXPECT_TRUE(runner.start().has_value());
  for (const auto& q : quotes) EXPECT_TRUE(runner.on_quote(q).has_value());
  EXPECT_TRUE(runner.stop().has_value());
  return runner.result();
}

}  // namespace

TEST(MaCrossSandbox, GoldenCrossBuysAndDeathCrossExitsWithSample) {
  const auto res = run_all(series(), {});
  ASSERT_EQ(res.bars.size(), 64u);

  ASSERT_EQ(res.decisions.size(), 2u) << "应只有一次金叉买入与一次死叉撤出";
  EXPECT_EQ(res.decisions[0].action, engine::DecisionAction::buy);
  EXPECT_EQ(res.decisions[0].qty, 100);
  EXPECT_EQ(res.decisions[0].model_version, strategy::MaCrossStrategy().version());
  EXPECT_EQ(res.decisions[0].model_version.rfind("ma-cross@1+", 0), 0u);
  EXPECT_NE(res.decisions[0].reason.find("金叉"), std::string::npos);
  EXPECT_EQ(res.decisions[1].action, engine::DecisionAction::exit);
  EXPECT_NE(res.decisions[1].reason.find("死叉"), std::string::npos);

  ASSERT_EQ(res.fills.size(), 2u);
  EXPECT_EQ(res.fills[0].action, engine::DecisionAction::buy);
  EXPECT_EQ(res.fills[1].action, engine::DecisionAction::exit);
  for (const auto& f : res.fills) EXPECT_GT(f.ts, f.decision_ts);
  EXPECT_GT(res.fills[0].price.v.raw(), 0);
  EXPECT_GT(res.fills[1].price.v.raw(), 0);

  ASSERT_EQ(res.samples.size(), 1u);
  EXPECT_EQ(res.samples[0].sample_id, "S-1");
  EXPECT_EQ(res.samples[0].decision_id, res.decisions[1].decision_id);
  EXPECT_EQ(res.samples[0].realized_pnl.v.raw(), res.fills[1].realized_pnl.v.raw());
  EXPECT_GT(res.samples[0].realized_pnl.v.raw(), 0);

  EXPECT_EQ(res.final_equity.v.raw(), res.final_cash.v.raw());
  EXPECT_GT(res.final_equity.v.raw(), core::Decimal::parse("10000000.00")->raw());
}

TEST(MaCrossSandbox, DecisionNeverSeesFutureBars) {
  const auto quotes = series();
  strategy::MaCrossStrategy strat;
  strategy::SandboxRunner runner(config("10000000.00"), strat, params({}));
  ASSERT_TRUE(runner.start().has_value());

  core::Timestamp last_bar_ts = 0;
  for (const auto& q : quotes) {
    const std::size_t before = runner.result().decisions.size();
    ASSERT_TRUE(runner.on_quote(q).has_value());
    const std::size_t after = runner.result().decisions.size();
    if (after > before) {
      const auto& d = runner.result().decisions.back();
      EXPECT_GE(d.ts, q.ts);
      EXPECT_GE(d.ts, last_bar_ts);
    }
    if (!runner.result().bars.empty()) last_bar_ts = runner.result().bars.back().ts;
  }
}

TEST(MaCrossSandbox, RepeatedRunsAreBitwiseIdentical) {
  const auto quotes = series();
  const auto a = run_all(quotes, {});
  const auto b = run_all(quotes, {});
  const auto c = run_all(quotes, {});
  EXPECT_EQ(a.fingerprint(), b.fingerprint());
  EXPECT_EQ(b.fingerprint(), c.fingerprint());
  EXPECT_EQ(a.fingerprint().size(), 64u);
}

TEST(MaCrossSandbox, StopBlocksNewDecisionsButKeepsMarkingAndDoesNotBackfill) {
  const auto quotes = series();
  strategy::MaCrossStrategy strat;
  strategy::SandboxRunner runner(config("10000000.00"), strat, params({}));
  ASSERT_TRUE(runner.start().has_value());

  for (std::size_t i = 0; i < 45; ++i) ASSERT_TRUE(runner.on_quote(quotes[i]).has_value());
  ASSERT_EQ(runner.result().decisions.size(), 1u);
  ASSERT_EQ(runner.result().fills.size(), 1u);
  const std::int64_t unrealized_at_stop = runner.ledger().unrealized().v.raw();
  const std::size_t bars_at_stop = runner.result().bars.size();

  // 停止决策：跨过死叉区间。行情与盯市继续，但不产生任何决策、成交或样本。
  runner.set_decision_running(false);
  for (std::size_t i = 45; i < 61; ++i) ASSERT_TRUE(runner.on_quote(quotes[i]).has_value());
  EXPECT_EQ(runner.result().decisions.size(), 1u);
  EXPECT_EQ(runner.result().fills.size(), 1u);
  EXPECT_EQ(runner.result().samples.size(), 0u);
  EXPECT_EQ(runner.ledger().position_qty("sh600519"), 100);
  EXPECT_GT(runner.result().bars.size(), bars_at_stop);
  EXPECT_NE(unrealized_at_stop, runner.ledger().unrealized().v.raw());
  EXPECT_EQ(runner.result().final_equity.v.raw(), runner.ledger().equity().v.raw());

  // 恢复：不补算停机期间已发生的死叉。
  runner.set_decision_running(true);
  for (std::size_t i = 61; i < quotes.size(); ++i) {
    ASSERT_TRUE(runner.on_quote(quotes[i]).has_value());
  }
  EXPECT_EQ(runner.result().decisions.size(), 1u);
  EXPECT_EQ(runner.result().fills.size(), 1u);
  EXPECT_EQ(runner.ledger().position_qty("sh600519"), 100);
}

TEST(MaCrossSandbox, CustomStrategyNeedsOnlyInterfaceAndRegistry) {
  class ProbeStrategy final : public strategy::Strategy {
   public:
    [[nodiscard]] std::string_view name() const noexcept override { return "probe"; }
    [[nodiscard]] std::string_view version() const noexcept override { return "probe@1"; }
    [[nodiscard]] strategy::ParamSchema schema() const override {
      strategy::ParamSchema s;
      s.add(strategy::ParamSpec{"lots", strategy::ParamType::integer, "10", true, 1.0, 1000.0,
                                "测试数量"});
      return s;
    }
    void on_bar(strategy::StrategyContext& ctx, const market::Bar& bar) override {
      if (ctx.position_qty(bar.symbol) == 0) {
        ctx.decide(engine::DecisionAction::buy, bar.symbol, ctx.param_int("lots"), "probe buy");
      }
    }
  };

  strategy::StrategyRegistry::instance().register_factory(
      "unit_probe", [] { return std::make_unique<ProbeStrategy>(); });
  auto strat = strategy::StrategyRegistry::instance().create("unit_probe");
  ASSERT_NE(strat, nullptr);
  const auto params = strat->schema().validate({{"lots", "20"}});
  ASSERT_TRUE(params.has_value());

  const auto quotes = series();
  strategy::RunConfig cfg = config("1000000.00");
  strategy::SandboxRunner runner(cfg, *strat, *params);
  ASSERT_TRUE(runner.start().has_value());
  for (const auto& q : quotes) ASSERT_TRUE(runner.on_quote(q).has_value());
  ASSERT_TRUE(runner.stop().has_value());
  ASSERT_FALSE(runner.result().decisions.empty());
  EXPECT_EQ(runner.result().decisions.front().qty, 20);
  EXPECT_EQ(runner.result().decisions.front().model_version, "probe@1");
  EXPECT_FALSE(runner.result().fills.empty());
  EXPECT_GE(runner.ledger().position_qty("sh600519"), 0);
}

TEST(MaCrossSandbox, FlaggedQuotesAreDisclosedButNeverTradedOrAggregated) {
  auto quotes = series();
  strategy::MaCrossStrategy clean_strat;
  strategy::SandboxRunner clean(config("10000000.00"), clean_strat, params({}));
  ASSERT_TRUE(clean.start().has_value());
  for (const auto& q : quotes) ASSERT_TRUE(clean.on_quote(q).has_value());
  ASSERT_TRUE(clean.stop().has_value());

  // 在第 10 根之前插入一条与第 9 根同时间戳的重复行情（带异常价格）。
  quotes.insert(quotes.begin() + 10, quote_at(9, 500.0));
  strategy::MaCrossStrategy dirty_strat;
  strategy::SandboxRunner dirty(config("10000000.00"), dirty_strat, params({}));
  ASSERT_TRUE(dirty.start().has_value());
  for (const auto& q : quotes) ASSERT_TRUE(dirty.on_quote(q).has_value());
  ASSERT_TRUE(dirty.stop().has_value());

  ASSERT_EQ(dirty.result().flagged_quotes.size(), 1u);
  EXPECT_TRUE(market::has_flag(dirty.result().flagged_quotes[0].quality, market::QualityFlag::duplicate));
  EXPECT_EQ(dirty.result().bars.size(), clean.result().bars.size());
  EXPECT_EQ(dirty.result().decisions.size(), clean.result().decisions.size());
  EXPECT_EQ(dirty.result().fingerprint(), clean.result().fingerprint());
}

namespace {

class LifecycleStrategy final : public strategy::Strategy {
 public:
  [[nodiscard]] std::string_view name() const noexcept override { return "probe_lifecycle"; }
  [[nodiscard]] std::string_view version() const noexcept override { return "probe-life@1"; }
  [[nodiscard]] strategy::ParamSchema schema() const override {
    strategy::ParamSchema s;
    s.add(strategy::ParamSpec{"lots", strategy::ParamType::integer, "200", true, 1.0, 10000.0, ""});
    return s;
  }
  void on_bar(strategy::StrategyContext& ctx, const market::Bar& bar) override {
    ++bars_seen;
    if (bars_seen == 1) ctx.target_position(bar.symbol, 200, "目标 200");
    if (bars_seen == 5) ctx.target_position(bar.symbol, 100, "目标 100");
    if (bars_seen == 10) ctx.target_position(bar.symbol, 0, "目标 0");
  }
  void on_fill(strategy::StrategyContext& ctx, const engine::VirtualFill& fill) override {
    (void)ctx;
    (void)fill;
    ++fill_count;
  }
  void on_timer(strategy::StrategyContext& ctx) override {
    (void)ctx;
    ++timer_count;
  }
  [[nodiscard]] std::string save_state() const override {
    return "fills=" + std::to_string(fill_count) + ";timers=" + std::to_string(timer_count);
  }
  void load_state(std::string_view state) override {
    loaded = true;
    const std::string s(state);
    const auto read_num = [&](const std::string& key) -> int {
      const auto pos = s.find(key + "=");
      if (pos == std::string::npos) return 0;
      return std::stoi(s.substr(pos + key.size() + 1));
    };
    fill_count = read_num("fills");
    timer_count = read_num("timers");
  }
  int bars_seen{0};
  int fill_count{0};
  int timer_count{0};
  bool loaded{false};
};

}  // namespace

TEST(MaCrossSandbox, TargetPositionFillCallbackTimerAndStateRoundTrip) {
  LifecycleStrategy strat;
  strategy::RunConfig cfg = config("1000000.00");
  cfg.timer_interval_ns = 10 * kMinuteNs;
  strategy::ParamSet p = strat.schema().validate({}).value();
  strategy::SandboxRunner runner(cfg, strat, p);
  ASSERT_TRUE(runner.start().has_value());
  for (const auto& q : series()) ASSERT_TRUE(runner.on_quote(q).has_value());
  ASSERT_TRUE(runner.stop().has_value());

  const auto& res = runner.result();
  ASSERT_EQ(res.decisions.size(), 3u);
  EXPECT_EQ(res.decisions[0].action, engine::DecisionAction::buy);
  EXPECT_EQ(res.decisions[0].qty, 200);
  EXPECT_EQ(res.decisions[1].action, engine::DecisionAction::sell);
  EXPECT_EQ(res.decisions[1].qty, 100);
  EXPECT_EQ(res.decisions[2].action, engine::DecisionAction::exit);
  ASSERT_EQ(res.fills.size(), 3u);
  ASSERT_EQ(res.samples.size(), 2u);
  EXPECT_EQ(strat.fill_count, 3);
  EXPECT_GE(strat.timer_count, 3);
  EXPECT_FALSE(res.model_disabled);
  EXPECT_EQ(res.final_state, strat.save_state());
  EXPECT_NE(res.final_state.find("fills=3"), std::string::npos);

  // 状态恢复：新实例从字符串载入内部状态。
  LifecycleStrategy resumed;
  resumed.load_state(res.final_state);
  EXPECT_TRUE(resumed.loaded);
  EXPECT_EQ(resumed.fill_count, 3);
  EXPECT_EQ(resumed.timer_count, strat.timer_count);
}

TEST(MaCrossSandbox, StrategyExceptionDisablesModelWithoutCrashingEngine) {
  class ThrowingStrategy final : public strategy::Strategy {
   public:
    [[nodiscard]] std::string_view name() const noexcept override { return "probe_throw"; }
    [[nodiscard]] std::string_view version() const noexcept override { return "throw@1"; }
    [[nodiscard]] strategy::ParamSchema schema() const override { return {}; }
    void on_bar(strategy::StrategyContext& ctx, const market::Bar& bar) override {
      (void)ctx;
      (void)bar;
      throw std::runtime_error("boom in on_bar");
    }
  };
  ThrowingStrategy strat;
  strategy::RunConfig cfg = config("1000000.00");
  strategy::ParamSet p = strat.schema().validate({}).value();
  strategy::SandboxRunner runner(cfg, strat, p);
  ASSERT_TRUE(runner.start().has_value());
  for (const auto& q : series()) ASSERT_TRUE(runner.on_quote(q).has_value());
  ASSERT_TRUE(runner.stop().has_value());

  const auto& res = runner.result();
  EXPECT_TRUE(res.model_disabled);
  EXPECT_NE(res.disabled_reason.find("boom in on_bar"), std::string::npos);
  EXPECT_TRUE(res.decisions.empty());
  EXPECT_TRUE(res.fills.empty());
  bool logged = false;
  for (const auto& line : res.logs) {
    if (line.find("禁用") != std::string::npos) logged = true;
  }
  EXPECT_TRUE(logged);
  EXPECT_EQ(res.final_cash.v.raw(), core::Decimal::parse("1000000.00")->raw());
  EXPECT_EQ(res.bars.size(), 64u);
}

TEST(MaCrossSandbox, FiveMinuteTimeframeAggregatesAlignedBars) {
  strategy::MaCrossStrategy strat;
  strategy::RunConfig cfg = config("10000000.00");
  cfg.timeframe = market::Timeframe::m5;
  strategy::SandboxRunner runner(cfg, strat, params({}));
  ASSERT_TRUE(runner.start().has_value());
  for (const auto& q : series()) ASSERT_TRUE(runner.on_quote(q).has_value());
  ASSERT_TRUE(runner.stop().has_value());
  const auto& bars = runner.result().bars;
  ASSERT_EQ(bars.size(), 12u);
  for (const auto& b : bars) {
    const std::int64_t offset = (b.ts + 8 * 3600 * 1'000'000'000LL) % (5 * kMinuteNs);
    EXPECT_EQ(offset, 0);
  }
}

TEST(MaCrossSandbox, WarmupHistorySeedsModelWithoutLeakingIntoResult) {
  // 25 根真实历史已封口 Bar（与 series() 前 25 段同价），预热后模型立即具备 MA20 计算窗口。
  std::vector<market::Bar> history;
  const auto base = base_ts();
  for (std::size_t i = 0; i < 25; ++i) {
    market::Bar b;
    b.ts = base - static_cast<core::Timestamp>(25 - i) * kMinuteNs;
    b.symbol = "sh600519";
    b.open = price_of(110.0 - 0.4 * static_cast<double>(i));
    b.high = b.open;
    b.low = b.open;
    b.close = b.open;
    b.volume_lots = 1000;
    history.push_back(b);
  }

  strategy::MaCrossStrategy warm_strat;
  strategy::SandboxRunner warm(config("10000000.00"), warm_strat, params({}));
  ASSERT_TRUE(warm.start().has_value());
  warm.warmup_history(history);
  // 预热本身不产生决策/成交/样本，也不进结果 Bar 与指纹。
  EXPECT_TRUE(warm.result().decisions.empty());
  EXPECT_TRUE(warm.result().fills.empty());
  EXPECT_TRUE(warm.result().bars.empty());

  // 只喂入上涨段的前 14 根实时行情：冷启动不足以凑满 MA20，预热后应能立即给出金叉决策。
  const auto quotes = series();
  for (std::size_t i = 25; i < 39; ++i) ASSERT_TRUE(warm.on_quote(quotes[i]).has_value());
  ASSERT_TRUE(warm.stop().has_value());
  EXPECT_FALSE(warm.result().decisions.empty());

  strategy::MaCrossStrategy cold_strat;
  strategy::SandboxRunner cold(config("10000000.00"), cold_strat, params({}));
  ASSERT_TRUE(cold.start().has_value());
  for (std::size_t i = 25; i < 39; ++i) ASSERT_TRUE(cold.on_quote(quotes[i]).has_value());
  ASSERT_TRUE(cold.stop().has_value());
  EXPECT_TRUE(cold.result().decisions.empty());
}

TEST(MaCrossSandbox, StrategySymbolAllowlistSkipsDecisionsForIndexLikeSymbols) {
  strategy::MaCrossStrategy strat;
  strategy::RunConfig cfg = config("10000000.00");
  // 白名单里没有 sh600519（模拟指数只聚合不交易）：Bar 仍产出，但不产生任何决策。
  cfg.strategy_symbols.insert("sz000001");
  strategy::SandboxRunner runner(cfg, strat, params({}));
  ASSERT_TRUE(runner.start().has_value());
  for (const auto& q : series()) ASSERT_TRUE(runner.on_quote(q).has_value());
  ASSERT_TRUE(runner.stop().has_value());
  EXPECT_TRUE(runner.result().decisions.empty());
  EXPECT_TRUE(runner.result().fills.empty());
  EXPECT_EQ(runner.result().bars.size(), 64u);
}

TEST(MaCrossSandbox, AShareTradingRulesRejectSameDayExitWithExplicitReason) {
  strategy::MaCrossStrategy strat;
  strategy::RunConfig cfg = config("10000000.00");
  cfg.assumptions.rules.enforce_lot_size = true;
  cfg.assumptions.rules.lot_size = 100;
  cfg.assumptions.rules.t_plus_one = true;
  cfg.assumptions.rules.price_limit = true;
  strategy::SandboxRunner runner(cfg, strat, params({}));
  ASSERT_TRUE(runner.start().has_value());
  for (const auto& q : series()) ASSERT_TRUE(runner.on_quote(q).has_value());
  ASSERT_TRUE(runner.stop().has_value());

  const auto& res = runner.result();
  ASSERT_EQ(res.decisions.size(), 2u);
  ASSERT_EQ(res.fills.size(), 1u);
  EXPECT_EQ(res.fills[0].action, engine::DecisionAction::buy);
  ASSERT_EQ(res.rejections.size(), 1u);
  EXPECT_EQ(res.rejections[0].reason, "t_plus_one");
  EXPECT_EQ(res.rejections[0].decision_id, res.decisions[1].decision_id);
  EXPECT_EQ(runner.ledger().position_qty("sh600519"), 100);
  EXPECT_EQ(res.final_equity.v.raw(), runner.ledger().equity().v.raw());
}
