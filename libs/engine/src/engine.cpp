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
                                            std::int64_t entry_fee) const {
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

  if (fill.buy) {
    if (position != 0 || cash <= 0 || fill.price_raw <= 0) return std::nullopt;
    const std::int64_t lot = config_.lot_size > 0 ? config_.lot_size : 1;
    const double unit_cost =
        static_cast<double>(fill.price_raw) * (1.0 + config_.fee_rate) * static_cast<double>(lot);
    if (unit_cost <= 0.0) return std::nullopt;
    const std::int64_t quantity =
        static_cast<std::int64_t>(std::floor(static_cast<double>(cash) / unit_cost)) * lot;
    if (quantity <= 0) return std::nullopt;
    const std::int64_t notional = qft::core::saturated_mul(fill.price_raw, quantity);
    fill.quantity = quantity;
    fill.fee_raw = static_cast<std::int64_t>(
        std::llround(static_cast<double>(notional) * config_.fee_rate));
    fill.pnl_raw = 0;
    fill.entry_price_raw = fill.price_raw;
    return fill;
  }

  if (position <= 0 || fill.price_raw <= 0) return std::nullopt;
  const std::int64_t notional = qft::core::saturated_mul(fill.price_raw, position);
  const std::int64_t fee = static_cast<std::int64_t>(
      std::llround(static_cast<double>(notional) * config_.fee_rate));
  const std::int64_t entry_notional = qft::core::saturated_mul(entry_price, position);
  fill.quantity = position;
  fill.fee_raw = fee;
  fill.pnl_raw = qft::core::saturated_sub(
      qft::core::saturated_sub(notional, entry_notional),
      qft::core::saturated_add(entry_fee, fee));
  fill.entry_price_raw = entry_price;
  return fill;
}

}  // namespace qft::engine
