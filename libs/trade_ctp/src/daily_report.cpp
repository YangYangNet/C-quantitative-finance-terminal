#include <qft/trade_ctp/daily_report.hpp>

#include <qft/core/decimal.hpp>

#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

namespace qft::trade_ctp {
namespace {

// 定点 raw（1e-8）转可读小数：保留 8 位，不做科学计数。
std::string fixed8(std::int64_t raw) {
  const bool negative = raw < 0;
  const std::uint64_t magnitude = negative ? static_cast<std::uint64_t>(-(raw + 1)) + 1U
                                           : static_cast<std::uint64_t>(raw);
  const std::uint64_t integer_part = magnitude / 100000000U;
  const std::uint64_t fraction_part = magnitude % 100000000U;
  char buffer[64];
  std::snprintf(buffer, sizeof(buffer), "%s%llu.%08llu", negative ? "-" : "",
                static_cast<unsigned long long>(integer_part),
                static_cast<unsigned long long>(fraction_part));
  return buffer;
}

std::string ratio(double value) {
  if (!std::isfinite(value)) return "0";
  char buffer[64];
  std::snprintf(buffer, sizeof(buffer), "%.8f", value);
  return buffer;
}

std::string json_escape(std::string_view text) {
  std::string out;
  out.reserve(text.size() + 8);
  for (const char ch : text) {
    switch (ch) {
      case '"':
        out += "\\\"";
        break;
      case '\\':
        out += "\\\\";
        break;
      case '\n':
        out += "\\n";
        break;
      default:
        out += ch;
        break;
    }
  }
  return out;
}

}  // namespace

DailyReport build_daily_report(const DailyReportInput& input) {
  DailyReport report;
  report.trading_day = input.trading_day;
  report.positions = input.positions;
  report.final_equity_raw = input.final_equity_raw;
  report.available_raw = input.available_raw;
  report.margin_raw = input.margin_raw;
  report.fee_rate = input.fee_rate;
  report.realized_pnl_raw = input.realized_pnl_raw;
  report.unmatched_closing_qty = input.unmatched_closing_qty;
  report.recon_diffs = input.recon_diffs;

  report.fill_count = static_cast<int>(input.fills.size());
  for (const DailyFill& fill : input.fills) {
    if (fill.closing) ++report.trade_count;
    // 成交额 = 价 × 手数 × 合约乘数；两级乘法都走饱和语义，溢出时置算术错误标志。
    // 手数是整数手（不是 1e-8 定点量），所以这里是纯整数乘法，不走 mul_fixed8。
    const std::int64_t price_times_qty =
        qft::core::saturated_mul(fill.price_raw, fill.qty);
    const std::int64_t notional = qft::core::saturated_mul(price_times_qty, input.multiplier);
    report.turnover_raw = qft::core::saturated_add(report.turnover_raw, notional);
    report.total_fee_raw = qft::core::saturated_add(
        report.total_fee_raw,
        static_cast<std::int64_t>(std::llround(static_cast<double>(notional) * input.fee_rate)));
  }
  if (input.final_equity_raw > 0) {
    report.turnover = static_cast<double>(report.turnover_raw) /
                      static_cast<double>(input.final_equity_raw);
    report.fee_ratio = static_cast<double>(report.total_fee_raw) /
                       static_cast<double>(input.final_equity_raw);
  }
  return report;
}

std::string daily_report_json(const DailyReport& report) {
  std::string out = "{\n";
  out += "  \"trading_day\": \"" + json_escape(report.trading_day) + "\",\n";
  out += "  \"fill_count\": " + std::to_string(report.fill_count) + ",\n";
  out += "  \"trade_count\": " + std::to_string(report.trade_count) + ",\n";
  out += "  \"total_fee_raw\": " + std::to_string(report.total_fee_raw) + ",\n";
  out += "  \"realized_pnl_raw\": " + std::to_string(report.realized_pnl_raw) + ",\n";
  out += "  \"turnover_raw\": " + std::to_string(report.turnover_raw) + ",\n";
  out += "  \"final_equity_raw\": " + std::to_string(report.final_equity_raw) + ",\n";
  out += "  \"available_raw\": " + std::to_string(report.available_raw) + ",\n";
  out += "  \"margin_raw\": " + std::to_string(report.margin_raw) + ",\n";
  out += "  \"unmatched_closing_qty\": " + std::to_string(report.unmatched_closing_qty) + ",\n";
  out += "  \"fee_rate\": " + ratio(report.fee_rate) + ",\n";
  out += "  \"turnover\": " + ratio(report.turnover) + ",\n";
  out += "  \"fee_ratio\": " + ratio(report.fee_ratio) + ",\n";
  out += "  \"recon_diffs\": " + std::to_string(report.recon_diffs) + ",\n";
  out += "  \"positions\": [";
  for (std::size_t i = 0; i < report.positions.size(); ++i) {
    const DailyPosition& position = report.positions[i];
    out += (i == 0 ? "\n    " : ",\n    ");
    out += "{\"instrument\": \"" + json_escape(position.instrument) + "\", \"qty\": " +
           std::to_string(position.qty) + "}";
  }
  if (!report.positions.empty()) out += "\n  ";
  out += "]\n}\n";
  return out;
}

std::string daily_report_markdown(const DailyReport& report) {
  std::string out = "# 交易日日报 " + report.trading_day + "\n\n";
  out += "| 指标 | 数值 |\n|---|---|\n";
  out += "| 成交笔数 | " + std::to_string(report.fill_count) + " |\n";
  out += "| 平仓笔数 | " + std::to_string(report.trade_count) + " |\n";
  out += "| 手续费 | " + fixed8(report.total_fee_raw) + " |\n";
  out += "| 已实现盈亏 | " + fixed8(report.realized_pnl_raw) + " |\n";
  out += "| 累计成交额 | " + fixed8(report.turnover_raw) + " |\n";
  out += "| 权益 | " + fixed8(report.final_equity_raw) + " |\n";
  out += "| 可用资金 | " + fixed8(report.available_raw) + " |\n";
  out += "| 占用保证金 | " + fixed8(report.margin_raw) + " |\n";
  out += "| 换手率 | " + ratio(report.turnover) + " |\n";
  out += "| 费率 | " + ratio(report.fee_ratio) + " |\n";
  out += "| 未配对平仓手数 | " + std::to_string(report.unmatched_closing_qty) + " |\n";
  out += "| 对账差异数 | " + std::to_string(report.recon_diffs) + " |\n";
  out += "\n## 持仓\n\n";
  if (report.positions.empty()) {
    out += "（空仓）\n";
  } else {
    out += "| 合约 | 净持仓 |\n|---|---|\n";
    for (const DailyPosition& position : report.positions) {
      out += "| " + position.instrument + " | " + std::to_string(position.qty) + " |\n";
    }
  }
  return out;
}

}  // namespace qft::trade_ctp
