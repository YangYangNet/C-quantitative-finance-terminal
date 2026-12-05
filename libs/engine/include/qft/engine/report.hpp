#pragma once

#include <qft/engine/engine.hpp>

#include <cstdint>
#include <string>
#include <vector>

namespace qft::engine {

// 绩效指标口径见 docs/subsystems/backtest.md §11/§15.3。所有比率均为小数形式
// （0.05 = 5%，可大于 1，例如 46.0 = 4600%），不是 0..1 的分数；金额字段是
// 定点 1e-8 的 raw int64。
struct Metrics {
  std::int64_t initial_equity_raw = 0;
  std::int64_t final_equity_raw = 0;
  double total_return = 0.0;     // (final-initial)/initial
  double cagr = 0.0;             // 年化收益，加密按 365 天；不可算/提前终止时为 0
  bool cagr_available = false;   // false 时 JSON 写 null，并给出 cagr_note
  double max_drawdown = 0.0;     // 0..1，峰值回撤
  int trade_count = 0;           // 平仓笔数（一次开平算一笔）
  int win_count = 0;
  int loss_count = 0;
  double win_rate = 0.0;         // 0..1，胜率按平仓笔统计
  double profit_factor = 0.0;    // 毛盈利/毛亏损；无亏损笔时为 0（JSON 写 null）
  double payoff_ratio = 0.0;     // 平均每笔盈利/平均每笔亏损；无亏损笔时为 0
  double turnover = 0.0;         // 累计成交额/初始权益
  double fee_ratio = 0.0;        // 累计手续费/初始权益
  double duration_days = 0.0;    // 首末 equity 点跨度（自然日）
  std::size_t bars_processed = 0;
  std::size_t invalid_bars = 0;
  std::size_t lookahead_violations = 0;
  std::size_t expired_orders = 0;
  std::size_t expired_insufficient_cash = 0;
  std::size_t expired_invalid_price = 0;
  std::size_t expired_already_held = 0;
  EndReason ended_reason = EndReason::EndOfFeed;
  std::size_t termination_bar = 0;
};

[[nodiscard]] Metrics compute_metrics(const BacktestResult& result,
                                      std::int64_t initial_cash_raw);

// 按 UTC 自然月汇总权益曲线。首月期初用 initial_cash_raw，之后每月期初用
// 上月月末权益，避免漏掉首月盈亏。bars 为该月覆盖的权益点数。
struct MonthlyReturn {
  std::string month;              // YYYY-MM（UTC）
  std::int64_t begin_equity_raw = 0;
  std::int64_t end_equity_raw = 0;
  double ret = 0.0;               // 小数形式，0.05 = 5%
  std::size_t bars = 0;
};

[[nodiscard]] std::vector<MonthlyReturn> compute_monthly_returns(
    const BacktestResult& result, std::int64_t initial_cash_raw);

// 输出 metrics.json。返回 true 表示写入成功。
[[nodiscard]] bool write_metrics_json(const Metrics& metrics, const std::string& path);

// 输出交易明细 CSV：含信号/成交时间、滑点、费用与已实现盈亏。
[[nodiscard]] bool write_trades_csv(const BacktestResult& result, const std::string& path);

// 输出自包含 equity 曲线 HTML（内嵌 SVG，无外部依赖，可离线打开），
// 同时叠加同周期 buy & hold 基准。点数超过 max_points 时等距抽样降采样。
[[nodiscard]] bool write_equity_html(const BacktestResult& result, const std::string& path,
                                     std::size_t max_points = 2000);

}  // namespace qft::engine
