#include "qft/strategy/ma_cross.hpp"

#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

namespace qft::strategy {

namespace {

// 1e-8 定点均线：sum(raw) / n，四舍五入，不经浮点累加。
core::Decimal mean_of(const std::vector<market::Bar>& bars, std::size_t end, std::size_t window) {
  std::int64_t sum = 0;
  for (std::size_t i = end - window; i < end; ++i) {
    sum = core::saturated_add(sum, bars[i].close.v.raw());
  }
  return core::Decimal::from_raw(core::mul_div_round(sum, 1, static_cast<std::int64_t>(window)));
}

}  // namespace

ParamSchema MaCrossStrategy::schema() const {
  ParamSchema s;
  s.add(ParamSpec{"fast", ParamType::integer, "5", true, 2.0, 60.0, "快线窗口（根）"});
  s.add(ParamSpec{"slow", ParamType::integer, "20", true, 3.0, 250.0, "慢线窗口（根）"});
  s.add(ParamSpec{"lots", ParamType::integer, "100", true, 100.0, 100000000.0,
                  "每次买入股数"});
  return s;
}

void MaCrossStrategy::on_start(StrategyContext& ctx) {
  fast_ = ctx.param_int("fast");
  slow_ = ctx.param_int("slow");
  lots_ = ctx.param_int("lots");
  if (fast_ >= slow_) {
    ctx.log("参数非法: fast 必须小于 slow");
    fast_ = 5;
    slow_ = 20;
  }
}

void MaCrossStrategy::on_bar(StrategyContext& ctx, const market::Bar& bar) {
  const auto window = static_cast<std::size_t>(slow_);
  // 需要当前与上一根各算一次慢线：共 slow + 1 根；不足即预热不决策。
  const std::vector<market::Bar> bars = ctx.history(bar.symbol, window + 1);
  if (bars.size() < window + 1) return;

  const std::size_t last = bars.size();
  const std::size_t f = static_cast<std::size_t>(fast_);

  const core::Decimal fast_now = mean_of(bars, last, f);
  const core::Decimal slow_now = mean_of(bars, last, window);
  const core::Decimal fast_prev = mean_of(bars, last - 1, f);
  const core::Decimal slow_prev = mean_of(bars, last - 1, window);

  const std::int64_t held = ctx.position_qty(bar.symbol);

  if (fast_prev <= slow_prev && fast_now > slow_now && held == 0) {
    ctx.decide(engine::DecisionAction::buy, bar.symbol, lots_,
               "金叉: MA" + std::to_string(fast_) + "=" + fast_now.to_string(4) + " 上穿 MA" +
                   std::to_string(slow_) + "=" + slow_now.to_string(4));
  } else if (fast_prev >= slow_prev && fast_now < slow_now && held > 0) {
    ctx.decide(engine::DecisionAction::exit, bar.symbol, 0,
               "死叉: MA" + std::to_string(fast_) + "=" + fast_now.to_string(4) + " 下穿 MA" +
                   std::to_string(slow_) + "=" + slow_now.to_string(4));
  }
}

}  // namespace qft::strategy
