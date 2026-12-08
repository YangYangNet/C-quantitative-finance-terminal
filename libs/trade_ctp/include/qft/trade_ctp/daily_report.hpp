#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace qft::trade_ctp {

// 日报里的一笔成交（本地 order_events 投影）。qty 是增量手数。
struct DailyFill {
  std::string order_ref;
  std::string instrument;
  std::int64_t qty{0};
  std::int64_t price_raw{0};  // 1e-8 定点成交价
  bool closing{false};        // 平仓成交；开仓成交为 false
};

struct DailyPosition {
  std::string instrument;
  std::int64_t qty{0};  // 净持仓（多正空负）
};

// 交易日日报。字段名与 M3 回测的 metrics.json 对齐：trade_count / turnover /
// fee_ratio / final_equity_raw 在两边含义一致；实盘独有的是成交明细与持仓。
struct DailyReport {
  std::string trading_day;
  int fill_count{0};         // 成交笔数（每次成交算一笔）
  int trade_count{0};        // 平仓笔数（与 metrics.json 同口径）
  std::int64_t total_fee_raw{0};
  std::int64_t realized_pnl_raw{0};
  std::int64_t turnover_raw{0};  // 累计成交额
  std::int64_t final_equity_raw{0};
  std::int64_t available_raw{0};
  std::int64_t margin_raw{0};
  std::int64_t unmatched_closing_qty{0};  // 配不上开仓的平仓手数（不猜盈亏）
  double fee_rate{0.0};
  double turnover{0.0};  // turnover_raw / final_equity_raw
  double fee_ratio{0.0};  // total_fee_raw / final_equity_raw
  std::vector<DailyPosition> positions;
  int recon_diffs{0};
};

// 日报输入：当日成交（本地投影）、柜台快照、费率、已实现盈亏与未配对平仓量。
struct DailyReportInput {
  std::string trading_day;
  std::vector<DailyFill> fills;
  std::vector<DailyPosition> positions;  // 柜台持仓
  std::int64_t final_equity_raw{0};
  std::int64_t available_raw{0};
  std::int64_t margin_raw{0};
  std::int64_t multiplier{1};         // 合约乘数：成交额 = 价 × 手数 × 乘数
  double fee_rate{0.0};                // 单边费率，口径同 engine 的 fee_rate
  std::int64_t realized_pnl_raw{0};    // 由调用方按开平配对算好
  std::int64_t unmatched_closing_qty{0};
  int recon_diffs{0};
};

[[nodiscard]] DailyReport build_daily_report(const DailyReportInput& input);

// JSON 文本：字段名与 metrics.json 对齐的部分同名同义。
[[nodiscard]] std::string daily_report_json(const DailyReport& report);

// Markdown 文本：给人看的一页纸，数值与 JSON 完全一致。
[[nodiscard]] std::string daily_report_markdown(const DailyReport& report);

}  // namespace qft::trade_ctp
