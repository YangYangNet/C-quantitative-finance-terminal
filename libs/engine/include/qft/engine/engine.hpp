#pragma once

#include <qft/core/decimal.hpp>
#include <qft/storage/bar_store.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <limits>
#include <vector>

namespace qft::engine {

using TimestampNs = qft::storage::TimestampNs;

// 回测时钟：只前进、不回退。所有时间戳来自 bar 的 ts，策略不得读系统时间，
// 这是"回测可复现"（ADR-008）的前提。
class BacktestClock {
 public:
  void advance(TimestampNs ts) noexcept {
    if (ts > now_) now_ = ts;
  }
  [[nodiscard]] TimestampNs now() const noexcept { return now_; }
  void reset() noexcept { now_ = 0; }

 private:
  TimestampNs now_ = 0;
};

// 策略目标仓位：0=空仓，1=满仓（可按资金比例扩展）。
enum class TargetPosition { Flat, Long };

// 策略接口：每根 bar 收口后调用一次，只依赖已经发生的行情与当前持仓。
// Strategy 不持有引擎指针，也不能下真实订单——输出目标仓位，由引擎撮合，
// 这样同一策略能在回测/模拟/实盘共用（ADR-013）。
class Strategy {
 public:
  virtual ~Strategy() = default;
  virtual void on_bar(const qft::storage::BarRow& bar, TargetPosition current,
                      BacktestClock& clock) = 0;
  [[nodiscard]] virtual TargetPosition target() const noexcept = 0;
  virtual void reset() noexcept = 0;
};

// 双均线：短均线上穿长均线 → 满仓；下穿 → 空仓。
// 均为定点价格（raw int64，1e-8）；用 double 只做比值判断，不累加金额。
class MaCrossStrategy final : public Strategy {
 public:
  MaCrossStrategy(std::size_t fast_period, std::size_t slow_period);

  void on_bar(const qft::storage::BarRow& bar, TargetPosition current,
              BacktestClock& clock) override;
  [[nodiscard]] TargetPosition target() const noexcept override { return target_; }
  void reset() noexcept override;

  [[nodiscard]] std::size_t bars_seen() const noexcept { return bars_seen_; }

 private:
  std::size_t fast_period_;
  std::size_t slow_period_;
  std::size_t bars_seen_ = 0;
  double fast_sum_ = 0.0;
  double slow_sum_ = 0.0;
  std::vector<std::int64_t> bars_;  // 滚动窗口，供滚出旧值时减去
  TargetPosition target_ = TargetPosition::Flat;
};

struct EquityPoint {
  TimestampNs ts = 0;
  std::int64_t equity_raw = 0;  // 定点 1e-8
  std::int64_t position = 0;    // 持仓数量（整数单位）
};

struct Trade {
  TimestampNs ts = 0;
  bool buy = false;
  std::int64_t price_raw = 0;
  std::int64_t quantity = 0;
};

struct BacktestResult {
  std::vector<EquityPoint> equity_curve;
  std::vector<Trade> trades;
  std::int64_t final_equity_raw = 0;
  std::size_t bars_processed = 0;
  double max_drawdown = 0.0;  // 0..1，基于权益曲线的峰值回撤
  bool arithmetic_saturated = false;  // 定点溢出被裁剪，之后不再开新仓
};

struct BacktestConfig {
  std::int64_t initial_cash_raw = 0;  // 定点 1e-8，例如 1000 元 = 100000000000
  double fee_rate = 0.0;              // 单边费率，0.0005 = 万五
  std::int64_t lot_size = 1;          // 每次买入的手数粒度，1 表示按 1 单位买
};

// 取下一根：兼容 `bool next(BarRow&)`（测试用内存 feed）与
// `Result<bool> next(BarRow&)`（storage::ReplayFeed）。注意 Result<bool> 的
// `operator bool()` 是 has_value()，直接 `while(feed.next())` 会把 ok(false)
// 当成 true 而无限循环——必须显式取 .value()。
namespace detail {
inline bool feed_next(bool ok, qft::storage::BarRow&) noexcept { return ok; }
inline bool feed_next(const qft::core::Result<bool>& result, qft::storage::BarRow&) {
  if (!result) return false;
  return result.value();
}
}  // namespace detail

// 最小闭环：从 Feed 逐根读 bar，策略给目标仓位，引擎在 bar 收盘价撮合。
template <typename FeedT>
BacktestResult run_backtest(FeedT& feed, Strategy& strategy, const BacktestConfig& config) {
  BacktestResult result;
  strategy.reset();
  BacktestClock clock;
  std::int64_t cash = config.initial_cash_raw;
  std::int64_t position = 0;
  std::int64_t peak_equity = config.initial_cash_raw;

  qft::storage::BarRow bar;
  while (detail::feed_next(feed.next(bar), bar)) {
    clock.advance(bar.ts);
    strategy.on_bar(bar, position == 0 ? TargetPosition::Flat : TargetPosition::Long, clock);
    const TargetPosition target = strategy.target();
    const std::int64_t price = bar.close;  // 收盘价撮合
    if (price <= 0) continue;              // 脏数据：跳过这根，不撮合

    if (result.arithmetic_saturated && target == TargetPosition::Long && position == 0) {
      continue;  // 已饱和：不再开新仓，避免复利算出虚假收益
    }
    if (target == TargetPosition::Long && position == 0 && cash > 0) {
      // 按可买手数取整：quantity = floor(cash / (price * lot)) * lot
      const double affordable = static_cast<double>(cash) /
                                (static_cast<double>(price) * static_cast<double>(config.lot_size));
      const std::int64_t quantity = static_cast<std::int64_t>(std::floor(affordable)) *
                                    config.lot_size;
      if (quantity > 0) {
        const std::int64_t notional = qft::core::saturated_mul(price, quantity);
        const std::int64_t fee = static_cast<std::int64_t>(
            std::llround(static_cast<double>(notional) * config.fee_rate));
        cash = qft::core::saturated_sub(cash, qft::core::saturated_add(notional, fee));
        position = quantity;
        result.trades.push_back({bar.ts, true, price, quantity});
      }
    } else if (target == TargetPosition::Flat && position > 0) {
      const std::int64_t notional = qft::core::saturated_mul(price, position);
      const std::int64_t fee = static_cast<std::int64_t>(
          std::llround(static_cast<double>(notional) * config.fee_rate));
      cash = qft::core::saturated_add(cash, qft::core::saturated_sub(notional, fee));
      result.trades.push_back({bar.ts, false, price, position});
      position = 0;
    }

    const std::int64_t equity =
        qft::core::saturated_add(cash, qft::core::saturated_mul(price, position));
    if (cash >= std::numeric_limits<std::int64_t>::max() / 2 ||
        equity >= std::numeric_limits<std::int64_t>::max() / 2) {
      result.arithmetic_saturated = true;
    }
    result.equity_curve.push_back({bar.ts, equity, position});
    peak_equity = std::max(peak_equity, equity);
    if (peak_equity > 0) {
      const double drawdown = 1.0 - static_cast<double>(equity) / static_cast<double>(peak_equity);
      result.max_drawdown = std::max(result.max_drawdown, std::max(0.0, drawdown));
    }
    ++result.bars_processed;
  }
  result.final_equity_raw = result.equity_curve.empty()
                                ? config.initial_cash_raw
                                : result.equity_curve.back().equity_raw;
  return result;
}

}  // namespace qft::engine
