#include <qft/engine/engine.hpp>

#include <algorithm>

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

}  // namespace qft::engine
