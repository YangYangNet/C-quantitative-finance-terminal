#include <qft/market/cross_flow_validator.hpp>

#include <qft/core/decimal.hpp>

#include <algorithm>
#include <cstdlib>
#include <limits>

namespace qft::market {
namespace {

constexpr std::size_t kMaxKeptMismatches = 200;

bool within(std::int64_t lhs, std::int64_t rhs, std::int64_t tolerance) {
  // 差值为 INT64_MIN 时 -diff 会溢出，改成无符号比较。
  const std::uint64_t a = static_cast<std::uint64_t>(lhs);
  const std::uint64_t b = static_cast<std::uint64_t>(rhs);
  const std::uint64_t diff = a >= b ? a - b : b - a;
  return diff <= static_cast<std::uint64_t>(tolerance);
}

}  // namespace

CrossFlowValidator::CrossFlowValidator(std::int64_t interval_ns)
    : interval_ns_(interval_ns > 0 ? interval_ns : 60LL * 1'000'000'000LL) {}

void CrossFlowValidator::on_agg_trade(const AggTradeRow& trade) {
  if (trade.ts <= 0 || trade.price <= 0 || trade.qty <= 0 || trade.symbol.empty()) return;
  const auto bucket = trade.ts / interval_ns_ * interval_ns_;
  trades_[{trade.symbol, bucket}].push_back(Trade{trade.trade_id, trade.price, trade.qty});
}

void CrossFlowValidator::on_kline(const KlineRow& row) {
  if (!row.closed || row.ts <= 0 || row.symbol.empty()) return;  // 未闭合根不能对拍
  if (start_ts_ > 0 && row.ts < start_ts_) return;               // 订阅前的分钟不完整
  klines_[{row.symbol, row.ts}] = row;
}

void CrossFlowValidator::mark_gap(std::int64_t ts_ns) {
  if (ts_ns <= 0) return;
  gap_minutes_.insert(ts_ns / interval_ns_ * interval_ns_);
}

CrossFlowStats CrossFlowValidator::finish() const {
  CrossFlowStats stats;
  const auto add_mismatch = [&](const Key& key, const char* field, std::int64_t expected,
                                std::int64_t actual) {
    ++stats.mismatch_count;
    if (stats.mismatches.size() < kMaxKeptMismatches) {
      stats.mismatches.push_back(
          CrossFlowMismatch{key.second, key.first, field, expected, actual});
    }
  };

  for (const auto& [key, row] : klines_) {
    if (gap_minutes_.count(key.second) != 0) continue;
    const auto found = trades_.find(key);
    if (found == trades_.end() || found->second.empty()) continue;
    ++stats.minutes_with_both;
    stats.trades += found->second.size();

    auto ordered = found->second;
    std::stable_sort(ordered.begin(), ordered.end(),
                     [](const Trade& a, const Trade& b) { return a.id < b.id; });
    std::int64_t high = std::numeric_limits<std::int64_t>::min();
    std::int64_t low = std::numeric_limits<std::int64_t>::max();
    std::int64_t volume = 0;
    std::int64_t turnover = 0;
    for (const auto& trade : ordered) {
      high = std::max(high, trade.price);
      low = std::min(low, trade.price);
      volume = qft::core::saturated_add(volume, trade.qty);
      turnover = qft::core::saturated_add(turnover, qft::core::mul_fixed8(trade.price, trade.qty));
    }
    const auto open = ordered.front().price;
    const auto close = ordered.back().price;

    // OHLC/成交量允许 1 个最小价位（1e-8）的解析误差；成交额每笔都有一次
    // 定点乘法舍入，容差按笔数线性放大。
    const std::int64_t price_tolerance = 1;
    const std::int64_t turnover_tolerance =
        static_cast<std::int64_t>(std::min<std::size_t>(ordered.size(), 10000)) + 1;
    const std::size_t before = stats.mismatch_count;
    if (!within(row.open, open, price_tolerance)) add_mismatch(key, "open", row.open, open);
    if (!within(row.high, high, price_tolerance)) add_mismatch(key, "high", row.high, high);
    if (!within(row.low, low, price_tolerance)) add_mismatch(key, "low", row.low, low);
    if (!within(row.close, close, price_tolerance)) add_mismatch(key, "close", row.close, close);
    if (!within(row.volume, volume, price_tolerance)) add_mismatch(key, "volume", row.volume, volume);
    if (!within(row.turnover, turnover, turnover_tolerance)) {
      add_mismatch(key, "turnover", row.turnover, turnover);
    }
    if (stats.mismatch_count == before) ++stats.matched_minutes;
  }
  return stats;
}

void CrossFlowValidator::clear() {
  trades_.clear();
  klines_.clear();
  gap_minutes_.clear();
  start_ts_ = 0;
}

}  // namespace qft::market
