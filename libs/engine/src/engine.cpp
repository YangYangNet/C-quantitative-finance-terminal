#include <qft/engine/engine.hpp>

#include <algorithm>
#include <cmath>

namespace qft::engine {

MaCrossStrategy::MaCrossStrategy(std::size_t fast_period, std::size_t slow_period)
    : fast_period_(std::max<std::size_t>(1, fast_period)),
      slow_period_(std::max<std::size_t>(1, slow_period)) {
  if (fast_period_ > slow_period_) std::swap(fast_period_, slow_period_);
}

void MaCrossStrategy::on_bar(const qft::storage::BarRow& bar, TargetPosition current,
                             BacktestClock& clock) {
  clock.advance(bar.ts);
  const double close = static_cast<double>(bar.close);
  fast_sum_ += close;
  slow_sum_ += close;
  if (bars_seen_ >= fast_period_) {
    fast_sum_ -= static_cast<double>(bars_[bars_seen_ - fast_period_]);
  }
  if (bars_seen_ >= slow_period_) {
    slow_sum_ -= static_cast<double>(bars_[bars_seen_ - slow_period_]);
  }
  bars_.push_back(bar.close);
  ++bars_seen_;
  if (bars_seen_ < slow_period_) return;  // 预热期不开仓

  const double fast = fast_sum_ / static_cast<double>(fast_period_);
  const double slow = slow_sum_ / static_cast<double>(slow_period_);
  if (fast > slow && current == TargetPosition::Flat) {
    target_ = TargetPosition::Long;
  } else if (fast < slow && current == TargetPosition::Long) {
    target_ = TargetPosition::Flat;
  }
}

void MaCrossStrategy::reset() noexcept {
  bars_.clear();
  bars_seen_ = 0;
  fast_sum_ = 0.0;
  slow_sum_ = 0.0;
  target_ = TargetPosition::Flat;
}

std::int64_t apply_slippage(std::int64_t price_raw, bool buy, std::int64_t bps) noexcept {
  if (price_raw <= 0 || bps <= 0) return price_raw;
  const double ratio = buy ? 1.0 + static_cast<double>(bps) / 10000.0
                           : 1.0 - static_cast<double>(bps) / 10000.0;
  if (ratio <= 0.0) return 0;
  return qft::core::Decimal::from_raw(price_raw).mul_ratio(ratio).raw();
}

void SimBroker::submit(TargetPosition target, const qft::storage::BarRow& signal_bar,
                       std::size_t signal_bar_index) {
  pending_ = PendingOrder{.target = target,
                          .signal_ts = signal_bar.ts,
                          .signal_bar = signal_bar_index,
                          .ref_close_raw = signal_bar.close};
}

std::optional<Fill> SimBroker::fill_on_open(const qft::storage::BarRow& bar,
                                            std::size_t fill_bar_index, std::int64_t cash,
                                            std::int64_t position, std::int64_t entry_price,
                                            std::int64_t entry_fee,
                                            ExpiredReason* rejection) const {
  const auto reject = [&](ExpiredReason reason) -> std::optional<Fill> {
    if (rejection) *rejection = reason;
    return std::nullopt;
  };
  if (!pending_) return std::nullopt;

  Fill fill;
  fill.signal_ts = pending_->signal_ts;
  fill.fill_ts = bar.ts;
  fill.signal_bar = pending_->signal_bar;
  fill.fill_bar = fill_bar_index;
  fill.buy = pending_->target == TargetPosition::Long;
  fill.ref_open_raw = bar.open;
  fill.price_raw = apply_slippage(bar.open, fill.buy, config_.slippage_bps);
  fill.slippage_raw = fill.buy ? fill.price_raw - bar.open : bar.open - fill.price_raw;
  fill.causal = fill_is_causal(fill);

  // §8 防未来函数：成交必须严格晚于产生信号的 bar。不在此处 assert 中止——
  // run_backtest 会拒收 causal=false 的 Fill 并以
  // EndReason::LookaheadViolation 显式终止（可被单测覆盖，Release 一致）。
  if (!fill.causal) return fill;

  constexpr std::int64_t kScale = qft::core::Decimal::kScale;
  const std::int64_t fee_factor = static_cast<std::int64_t>(std::llround(
      std::clamp(config_.fee_rate, 0.0, 0.9999) * static_cast<double>(kScale)));

  if (fill.buy) {
    if (position != 0) return reject(ExpiredReason::AlreadyHeld);
    if (fill.price_raw <= 0) return reject(ExpiredReason::InvalidPrice);
    // 小数手 sizing：现金低于最低名义额时，后续每根都只能是"提交→撤销"空转。
    if (cash <= 0 || cash < config_.min_notional_raw) {
      return reject(ExpiredReason::InsufficientCash);
    }
    const std::int64_t step = config_.quantity_step_raw > 0 ? config_.quantity_step_raw : 10000;
    const double reserve = std::clamp(config_.cash_reserve_ratio, 0.0, 0.5);
    const std::int64_t budget =
        cash - static_cast<std::int64_t>(std::llround(static_cast<double>(cash) * reserve));
    if (budget <= 0) return reject(ExpiredReason::InsufficientCash);

    // 每 step 的总成本（含手续费）仍是 1e-8 定点，全程整数运算，无 double 截断误差。
    const std::int64_t price_with_fee = qft::core::saturated_add(
        fill.price_raw, qft::core::mul_fixed8(fill.price_raw, fee_factor));
    const std::int64_t cost_per_step = qft::core::mul_fixed8(price_with_fee, step);
    if (cost_per_step <= 0) return reject(ExpiredReason::InvalidPrice);
    std::int64_t steps = budget / cost_per_step;  // floor
    if (steps <= 0) return reject(ExpiredReason::InsufficientCash);

    // 四舍五入可能让"名义额+费用"比 budget 多 1 raw，退回一个 step 保证不透支。
    std::int64_t notional = 0;
    std::int64_t fee = 0;
    std::int64_t quantity_raw = 0;
    while (steps > 0) {
      quantity_raw = qft::core::saturated_mul(steps, step);
      notional = qft::core::mul_fixed8(fill.price_raw, quantity_raw);
      fee = qft::core::mul_fixed8(notional, fee_factor);
      if (qft::core::saturated_add(notional, fee) <= cash) break;
      --steps;
    }
    if (steps <= 0 || quantity_raw <= 0) return reject(ExpiredReason::InsufficientCash);

    fill.quantity_raw = quantity_raw;
    fill.fee_raw = fee;
    fill.pnl_raw = 0;
    fill.entry_price_raw = fill.price_raw;
    return fill;
  }

  if (position <= 0) return reject(ExpiredReason::AlreadyHeld);
  if (fill.price_raw <= 0) return reject(ExpiredReason::InvalidPrice);
  const std::int64_t notional = qft::core::mul_fixed8(fill.price_raw, position);
  const std::int64_t fee = qft::core::mul_fixed8(notional, fee_factor);
  const std::int64_t entry_notional = qft::core::mul_fixed8(entry_price, position);
  fill.quantity_raw = position;
  fill.fee_raw = fee;
  fill.pnl_raw = qft::core::saturated_sub(
      qft::core::saturated_sub(notional, entry_notional),
      qft::core::saturated_add(entry_fee, fee));
  fill.entry_price_raw = entry_price;
  return fill;
}

}  // namespace qft::engine
