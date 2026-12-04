#pragma once

#include <qft/core/decimal.hpp>
#include <qft/storage/bar_store.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <limits>
#include <optional>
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
  std::int64_t equity_raw = 0;     // 定点 1e-8
  std::int64_t position_raw = 0;   // 持仓数量，定点 1e-8（0.0001 BTC = 10000）
};

// 成交明细。ts/fill_bar 是实际成交 bar；signal_ts/signal_bar 是产生信号的 bar。
// 防未来函数断言要求 fill_ts > signal_ts（docs/subsystems/backtest.md §8）。
struct Trade {
  TimestampNs ts = 0;
  bool buy = false;
  std::int64_t price_raw = 0;
  std::int64_t quantity_raw = 0;    // 数量，定点 1e-8（可小数）
  std::int64_t fee_raw = 0;          // 本笔手续费（定点 1e-8，正数）
  std::int64_t pnl_raw = 0;         // 仅卖出笔：已实现盈亏（含双边费用），买入笔为 0
  std::int64_t entry_price_raw = 0; // 仅卖出笔：对应开仓价，便于核对
  TimestampNs signal_ts = 0;        // 信号 bar 的时间戳
  std::size_t signal_bar = 0;       // 信号 bar 序号（1-based）
  std::size_t fill_bar = 0;         // 成交 bar 序号（1-based）
  std::int64_t slippage_raw = 0;    // 相对 open 的每股滑点绝对值（定点 1e-8）
};

// 信号在 bar 收口时进入队列，下一根 bar 的 open 成交。
struct PendingOrder {
  TargetPosition target = TargetPosition::Flat;
  TimestampNs signal_ts = 0;
  std::size_t signal_bar = 0;
  std::int64_t ref_close_raw = 0;
  std::size_t age_bars = 0;  // 已等待的根数：submit 当根为 0
};

struct Fill {
  TimestampNs signal_ts = 0;
  TimestampNs fill_ts = 0;
  std::size_t signal_bar = 0;
  std::size_t fill_bar = 0;
  bool buy = false;
  std::int64_t price_raw = 0;
  std::int64_t ref_open_raw = 0;
  std::int64_t slippage_raw = 0;
  std::int64_t quantity_raw = 0;
  std::int64_t fee_raw = 0;
  std::int64_t pnl_raw = 0;
  std::int64_t entry_price_raw = 0;
  bool causal = true;  // false 表示 fill_ts <= signal_ts，引擎会拒绝并记录违规
};

[[nodiscard]] inline bool fill_is_causal(const Fill& fill) noexcept {
  return fill.fill_ts > fill.signal_ts;
}

// 挂单撮合失败原因：用于拆分 expired_orders，避免"50 万张立即撤销"无法归因。
enum class ExpiredReason { None, InsufficientCash, InvalidPrice, AlreadyHeld };

struct BacktestConfig {
  std::int64_t initial_cash_raw = 0;  // 定点 1e-8，例如 1000 元 = 100000000000
  double fee_rate = 0.0;              // 单边费率，0.0005 = 万五
  std::int64_t slippage_bps = 0;      // 买 +bps / 卖 -bps，整数基点
  // 小数手 sizing：数量按 1e-8 定点，默认最小变动单位 0.0001 单位。
  // 买入量 = floor(可用现金 / (成交价*(1+费率)) / step) * step。
  std::int64_t quantity_step_raw = 10'000;                      // 0.0001
  std::int64_t min_notional_raw = 10 * qft::core::Decimal::kScale;  // 最低名义额 10 元
  double cash_reserve_ratio = 0.01;                             // 预留 1% 现金
  // 挂单有效期（根）：1 = 只在信号的下一根 open 尝试一次，失败即撤销（GTC-1）。
  // 0 表示无限期（旧语义，订单持续有效直到目标变化，不推荐）。
  std::size_t max_pending_bars = 1;
};

// 对 open 施加保守滑点：买 +bps，卖 -bps。bps 为整数基点（1 bp = 0.01%）。
[[nodiscard]] std::int64_t apply_slippage(std::int64_t price_raw, bool buy,
                                          std::int64_t bps) noexcept;

// SimBroker：只持有"信号 → 下一根 open"的事件队列与撮合价格模型；
// 账户现金/持仓由 run_backtest 维护，便于同一撮合器接不同组合实现。
class SimBroker {
 public:
  explicit SimBroker(BacktestConfig config) noexcept : config_(config) {}

  void submit(TargetPosition target, const qft::storage::BarRow& signal_bar,
              std::size_t signal_bar_index);
  [[nodiscard]] bool has_pending() const noexcept { return pending_.has_value(); }
  void clear_pending() noexcept { pending_.reset(); }
  // 挂单已等待的根数（submit 当根为 0）；供 run_backtest 判断是否超过有效期。
  [[nodiscard]] std::size_t pending_age() const noexcept {
    return pending_ ? pending_->age_bars : 0;
  }
  void age_pending() noexcept {
    if (pending_) ++pending_->age_bars;
  }

  // 在下一根 bar 的 open 撮合。传入当前账户状态仅用于计算数量与盈亏。
  [[nodiscard]] std::optional<Fill> fill_on_open(const qft::storage::BarRow& bar,
                                                 std::size_t fill_bar_index,
                                                 std::int64_t cash, std::int64_t position,
                                                 std::int64_t entry_price,
                                                 std::int64_t entry_fee,
                                                 ExpiredReason* rejection = nullptr) const;

 private:
  BacktestConfig config_;
  std::optional<PendingOrder> pending_;
};

// 回测终止原因。异常终止必须显式报告位置，不能静默 continue 造成
// "输出像正常结束、实际只跑了一部分"的假象。
// - ArithmeticSaturated：定点金额溢出（数值不可信）；
// - LookaheadViolation：成交 ts <= 信号 ts（未来函数，结果无效），与算术溢出分开；
// - InsufficientCash：现金低于最低名义额或可买数量不足一个 step，继续跑只会逐根
//   空转（旧实现因此 50 万次"提交→撤销"），显式终止。
enum class EndReason {
  EndOfFeed,
  ArithmeticSaturated,
  LookaheadViolation,
  InsufficientCash
};

struct BacktestResult {
  std::int64_t initial_cash_raw = 0;
  std::int64_t final_equity_raw = 0;
  std::vector<EquityPoint> equity_curve;
  std::vector<std::int64_t> mark_prices;  // 与 equity_curve 等长，供 buy&hold 对比
  std::vector<Trade> trades;
  std::size_t bars_processed = 0;   // 恒等于 equity_curve.size()
  double max_drawdown = 0.0;        // 0..1，基于权益曲线的峰值回撤
  bool arithmetic_saturated = false;  // 兼容旧字段：等价于 ended_reason==ArithmeticSaturated
  EndReason ended_reason = EndReason::EndOfFeed;
  std::size_t termination_bar = 0;  // 终止时的 bar 序号（1-based）；0 表示正常跑完
  TimestampNs termination_ts = 0;   // 终止 bar 的时间戳
  std::size_t invalid_bars = 0;     // open/close<=0 的脏数据 bar 数
  std::size_t lookahead_violations = 0;  // 成交 ts <= 信号 ts 的违规次数（应为 0）
  std::size_t pending_at_end = 0;        // 结束时仍未成交的信号数（应为 0 或 1）
  std::size_t expired_orders = 0;   // 撮合失败/超期被撤销的挂单数
  std::size_t expired_insufficient_cash = 0;
  std::size_t expired_invalid_price = 0;
  std::size_t expired_already_held = 0;
  std::size_t insufficient_cash_terminations = 0;  // 资金不足以继续交易而终止的次数（0/1）
  std::int64_t total_fee_raw = 0;   // 累计手续费（定点 1e-8）
};

// 不保存 equity 曲线的轻量结果，供参数扫描使用。
struct BacktestSummary {
  std::int64_t final_equity_raw = 0;
  std::int64_t total_fee_raw = 0;
  std::size_t bars_processed = 0;
  std::size_t trade_count = 0;
  std::size_t invalid_bars = 0;
  std::size_t lookahead_violations = 0;
  std::size_t expired_orders = 0;
  std::size_t expired_insufficient_cash = 0;
  std::size_t expired_invalid_price = 0;
  std::size_t expired_already_held = 0;
  double max_drawdown = 0.0;
  EndReason ended_reason = EndReason::EndOfFeed;
  std::size_t termination_bar = 0;
  TimestampNs termination_ts = 0;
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

template <typename FeedT>
BacktestResult run_backtest_impl(FeedT& feed, Strategy& strategy, const BacktestConfig& config,
                                 bool record_equity) {
  BacktestResult result;
  result.initial_cash_raw = config.initial_cash_raw;
  strategy.reset();
  BacktestClock clock;
  SimBroker broker(config);
  std::int64_t cash = config.initial_cash_raw;
  std::int64_t position = 0;
  std::int64_t peak_equity = config.initial_cash_raw;
  std::int64_t last_equity = config.initial_cash_raw;
  std::int64_t last_valid_price = 0;  // 脏数据 bar 的盯市价
  std::int64_t entry_price = 0;       // 当前持仓的开仓价
  std::int64_t entry_fee = 0;         // 开仓笔手续费
  const std::int64_t sat_limit = std::numeric_limits<std::int64_t>::max() / 2;

  qft::storage::BarRow bar;
  std::size_t bar_index = 0;
  while (detail::feed_next(feed.next(bar), bar)) {
    ++bar_index;
    clock.advance(bar.ts);
    const bool valid_open = bar.open > 0;
    const bool valid_close = bar.close > 0;
    if (!valid_open || !valid_close) ++result.invalid_bars;

    // 1) 先处理上一根收口时进入队列的信号：只在下一根 open 成交。
    ExpiredReason rejection = ExpiredReason::None;
    bool stop_lookahead = false;
    bool stop_insufficient = false;
    if (broker.has_pending() && valid_open) {
      const auto fill =
          broker.fill_on_open(bar, bar_index, cash, position, entry_price, entry_fee, &rejection);
      if (fill) {
        if (!fill->causal) {
          // 未来函数：独立终止原因，不复用 ArithmeticSaturated（那是数值溢出）。
          ++result.lookahead_violations;
          stop_lookahead = true;  // 本根仍记权益点，保持 termination_bar == bars_processed
        } else {
          if (fill->buy) {
            const std::int64_t notional =
                qft::core::mul_fixed8(fill->price_raw, fill->quantity_raw);
            cash =
                qft::core::saturated_sub(cash, qft::core::saturated_add(notional, fill->fee_raw));
            position = fill->quantity_raw;
            entry_price = fill->price_raw;
            entry_fee = fill->fee_raw;
          } else {
            const std::int64_t notional =
                qft::core::mul_fixed8(fill->price_raw, fill->quantity_raw);
            cash =
                qft::core::saturated_add(cash, qft::core::saturated_sub(notional, fill->fee_raw));
            const std::int64_t entry_notional =
                qft::core::mul_fixed8(fill->entry_price_raw, fill->quantity_raw);
            const std::int64_t pnl = qft::core::saturated_sub(
                qft::core::saturated_sub(notional, entry_notional),
                qft::core::saturated_add(entry_fee, fill->fee_raw));
            position = 0;
            entry_price = 0;
            entry_fee = 0;
            result.trades.push_back(
                Trade{.ts = fill->fill_ts,
                      .buy = false,
                      .price_raw = fill->price_raw,
                      .quantity_raw = fill->quantity_raw,
                      .fee_raw = fill->fee_raw,
                      .pnl_raw = pnl,
                      .entry_price_raw = fill->entry_price_raw,
                      .signal_ts = fill->signal_ts,
                      .signal_bar = fill->signal_bar,
                      .fill_bar = fill->fill_bar,
                      .slippage_raw = fill->slippage_raw});
          }
          if (fill->buy) {
            result.trades.push_back(
                Trade{.ts = fill->fill_ts,
                      .buy = true,
                      .price_raw = fill->price_raw,
                      .quantity_raw = fill->quantity_raw,
                      .fee_raw = fill->fee_raw,
                      .pnl_raw = 0,
                      .entry_price_raw = fill->price_raw,
                      .signal_ts = fill->signal_ts,
                      .signal_bar = fill->signal_bar,
                      .fill_bar = fill->fill_bar,
                      .slippage_raw = fill->slippage_raw});
          }
          result.total_fee_raw = qft::core::saturated_add(result.total_fee_raw, fill->fee_raw);
          broker.clear_pending();
        }
      }
    } else if (broker.has_pending() && !valid_open) {
      rejection = ExpiredReason::InvalidPrice;  // open<=0 的脏数据 bar 不撮合
    }

    // 挂单失败原因分类 + 有效期。资金/数量粒度不足是终态（否则每根 bar 都会
    // 重复"提交→撤销"，旧版 525600 根里刷出 498076 张无效订单）；其他原因
    // 按 GTC-1 撤销并分类计数，max_pending_bars=0 保留永久有效旧语义。
    if (broker.has_pending()) {
      broker.age_pending();
      if (rejection == ExpiredReason::InsufficientCash) {
        ++result.expired_orders;
        ++result.expired_insufficient_cash;
        ++result.insufficient_cash_terminations;
        broker.clear_pending();
        stop_insufficient = true;
      } else if (config.max_pending_bars > 0 &&
                 broker.pending_age() >= config.max_pending_bars) {
        broker.clear_pending();
        ++result.expired_orders;
        if (rejection == ExpiredReason::InvalidPrice) {
          ++result.expired_invalid_price;
        } else if (rejection == ExpiredReason::AlreadyHeld) {
          ++result.expired_already_held;
        }
      }
    }

    // 2) bar 收口后才把行情交给策略；本根产生的信号绝不本根成交。
    if (valid_close && !stop_lookahead && !stop_insufficient) {
      last_valid_price = bar.close;
      const TargetPosition current = position == 0 ? TargetPosition::Flat : TargetPosition::Long;
      strategy.on_bar(bar, current, clock);
      const TargetPosition target = strategy.target();
      if (target != current) broker.submit(target, bar, bar_index);
    }

    // 3) 用收盘价盯市并记录权益点。
    const std::int64_t mark_price = valid_close ? bar.close : last_valid_price;
    const std::int64_t equity =
        qft::core::saturated_add(cash, qft::core::mul_fixed8(mark_price, position));
    if (record_equity) {
      result.equity_curve.push_back({bar.ts, equity, position});
      result.mark_prices.push_back(mark_price);
    }
    last_equity = equity;
    ++result.bars_processed;
    peak_equity = std::max(peak_equity, equity);
    if (peak_equity > 0) {
      const double drawdown = 1.0 - static_cast<double>(equity) / static_cast<double>(peak_equity);
      result.max_drawdown = std::max(result.max_drawdown, std::max(0.0, drawdown));
    }

    if (stop_lookahead) {
      result.ended_reason = EndReason::LookaheadViolation;
      result.termination_bar = result.bars_processed;
      result.termination_ts = bar.ts;
      break;
    }
    if (stop_insufficient) {
      result.ended_reason = EndReason::InsufficientCash;
      result.termination_bar = result.bars_processed;
      result.termination_ts = bar.ts;
      break;
    }

    // 定点溢出：显式终止并记录发生位置，CLI 打印"第 N 根因定点溢出终止"。
    if (cash >= sat_limit || equity >= sat_limit) {
      result.arithmetic_saturated = true;
      result.ended_reason = EndReason::ArithmeticSaturated;
      result.termination_bar = result.bars_processed;
      result.termination_ts = bar.ts;
      break;
    }
  }
  result.pending_at_end = broker.has_pending() ? 1U : 0U;
  result.final_equity_raw = result.bars_processed == 0 ? config.initial_cash_raw : last_equity;
  return result;
}
}  // namespace detail

// 最小闭环：从 Feed 逐根读 bar，信号下一根 open ± 滑点成交（ADR-017）。
// 每根 bar 必定产生一个 equity 点并计入 bars_processed（脏数据用上一有效价盯市），
// 因此 equity_curve.size() == bars_processed 恒成立。定点溢出时显式终止并写入
// ended_reason/termination_bar/termination_ts，绝不静默 continue 造成假象。
template <typename FeedT>
BacktestResult run_backtest(FeedT& feed, Strategy& strategy, const BacktestConfig& config) {
  return detail::run_backtest_impl(feed, strategy, config, true);
}

// 参数扫描专用：不保存 equity 曲线，避免每个参数组合都分配数十万点。
template <typename FeedT>
BacktestSummary run_backtest_summary(FeedT& feed, Strategy& strategy, const BacktestConfig& config) {
  const BacktestResult result = detail::run_backtest_impl(feed, strategy, config, false);
  BacktestSummary summary;
  summary.final_equity_raw = result.final_equity_raw;
  summary.total_fee_raw = result.total_fee_raw;
  summary.bars_processed = result.bars_processed;
  for (const auto& t : result.trades) {
    if (!t.buy) ++summary.trade_count;
  }
  summary.invalid_bars = result.invalid_bars;
  summary.lookahead_violations = result.lookahead_violations;
  summary.expired_orders = result.expired_orders;
  summary.expired_insufficient_cash = result.expired_insufficient_cash;
  summary.expired_invalid_price = result.expired_invalid_price;
  summary.expired_already_held = result.expired_already_held;
  summary.max_drawdown = result.max_drawdown;
  summary.ended_reason = result.ended_reason;
  summary.termination_bar = result.termination_bar;
  summary.termination_ts = result.termination_ts;
  return summary;
}

}  // namespace qft::engine
