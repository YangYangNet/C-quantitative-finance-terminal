#include <qft/market/bar_aggregator.hpp>

#include <algorithm>
#include <chrono>

namespace qft::market {
namespace {

std::int64_t bucket_of(std::int64_t ts_ns, std::chrono::milliseconds interval) {
  const auto step = std::chrono::duration_cast<std::chrono::nanoseconds>(interval).count();
  return ts_ns / step;  // 负 ts 未定义但行情 ts 恒为正
}

std::int64_t midpoint_raw(const MarketTick& tick) {
  // 中点避免把买一价当成交价造成的系统性偏移；对拍历史 bar 时同口径计算。
  return (tick.bid_price_raw + tick.ask_price_raw) / 2;
}

}  // namespace

BarAggregator::BarAggregator(std::chrono::milliseconds interval,
                             qft::core::TradingCalendar calendar)
    : interval_(interval > std::chrono::milliseconds{0} ? interval : std::chrono::minutes{1}),
      calendar_(std::move(calendar)) {}

std::optional<qft::storage::BarRow> BarAggregator::feed(const MarketTick& tick) {
  if (tick.ts <= 0 || tick.bid_price_raw <= 0 || tick.ask_price_raw <= 0) return std::nullopt;
  const auto bucket = bucket_of(tick.ts, interval_);
  if (current_ && bucket != current_bucket_) {
    std::optional<qft::storage::BarRow> closed = std::move(current_);
    current_.reset();
    ++emitted_;
    current_bucket_ = bucket;
    current_ = make_bar(tick);
    return closed;
  }
  if (!current_) {
    current_bucket_ = bucket;
    current_ = make_bar(tick);
    return std::nullopt;
  }
  // 同一桶内更新 high/low/close，close_ts 跟随最新 tick，volume 累加。
  const auto price = midpoint_raw(tick);
  current_->high = std::max(current_->high, price);
  current_->low = std::min(current_->low, price);
  current_->close = price;
  current_->close_ts = tick.ts;
  current_->volume += tick.bid_qty_raw + tick.ask_qty_raw;
  return std::nullopt;
}

std::optional<qft::storage::BarRow> BarAggregator::finish() {
  if (!current_) return std::nullopt;
  std::optional<qft::storage::BarRow> last = std::move(current_);
  current_.reset();
  ++emitted_;
  return last;
}

qft::storage::BarRow BarAggregator::make_bar(const MarketTick& tick) const {
  qft::storage::BarRow bar;
  const auto price = midpoint_raw(tick);
  bar.ts = (current_bucket_ * std::chrono::duration_cast<std::chrono::nanoseconds>(interval_).count());
  bar.close_ts = tick.ts;
  bar.symbol = tick.symbol;
  bar.open = bar.high = bar.low = bar.close = price;
  bar.settlement = 0;
  bar.volume = tick.bid_qty_raw + tick.ask_qty_raw;
  bar.turnover = 0;
  bar.open_interest = 0;
  bar.bar_index = 0;
  return bar;
}

qft::core::TradingDay BarAggregator::trading_day(std::int64_t ts_ns) const noexcept {
  const auto ts = qft::core::Timestamp{std::chrono::nanoseconds{ts_ns}};
  return qft::core::trading_day_of(ts, calendar_);
}

}  // namespace qft::market
