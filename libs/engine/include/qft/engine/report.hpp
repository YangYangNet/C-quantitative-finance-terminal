#pragma once

#include <qft/engine/engine.hpp>

#include <cstdint>
#include <string>

namespace qft::engine {

// 绩效指标口径见 docs/subsystems/backtest.md §11。所有比率均为 0..1 的
// 分数（不是百分数）；金额字段是定点 1e-8 的 raw int64。
struct Metrics {
  std::int64_t initial_equity_raw = 0;
  std::int64_t final_equity_raw = 0;
  double total_return = 0.0;     // (final-initial)/initial
  double cagr = 0.0;             // 年化收益，加密按 365 天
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
  EndReason ended_reason = EndReason::EndOfFeed;
  std::size_t termination_bar = 0;
};

[[nodiscard]] Metrics compute_metrics(const BacktestResult& result,
                                      std::int64_t initial_cash_raw);

// 输出 metrics.json。返回 true 表示写入成功。
[[nodiscard]] bool write_metrics_json(const Metrics& metrics, const std::string& path);

// 输出自包含 equity 曲线 HTML（内嵌 SVG，无外部依赖，可离线打开）。
// 点数超过 max_points 时按等距抽样降采样，同时保留首尾与极值点。
[[nodiscard]] bool write_equity_html(const BacktestResult& result, const std::string& path,
                                     std::size_t max_points = 2000);

}  // namespace qft::engine
