#include <qft/engine/report.hpp>

#include <qft/core/decimal.hpp>
#include <qft/storage/bar_store.hpp>

#include <algorithm>
#include <cmath>
#include <fstream>
#include <iomanip>
#include <limits>
#include <sstream>
#include <string>

namespace qft::engine {
namespace {

// 输出定点金额为元字符串（避免 JSON 里出现大整数精度问题）。
std::string yuan(std::int64_t raw) { return qft::core::Decimal::from_raw(raw).to_string(2); }

// 对 double 做有限性保护，NaN/Inf 一律写 0，保证 JSON 合法。
double finite(double v) { return std::isfinite(v) ? v : 0.0; }

// JSON 字符串转义（本模块只写固定 key 与调用方传入的 path，不含外部文本）。
std::string json_escape(const std::string& s) {
  std::string out;
  out.reserve(s.size() + 2);
  for (char c : s) {
    switch (c) {
      case '"': out += "\\\""; break;
      case '\\': out += "\\\\"; break;
      case '\n': out += "\\n"; break;
      case '\r': out += "\\r"; break;
      case '\t': out += "\\t"; break;
      default: out += c; break;
    }
  }
  return out;
}

}  // namespace

Metrics compute_metrics(const BacktestResult& result, std::int64_t initial_cash_raw) {
  Metrics m;
  m.initial_equity_raw = initial_cash_raw;
  m.final_equity_raw = result.final_equity_raw;
  m.bars_processed = result.bars_processed;
  m.invalid_bars = result.invalid_bars;
  m.ended_reason = result.ended_reason;
  m.termination_bar = result.termination_bar;
  m.max_drawdown = result.max_drawdown;

  const double initial = static_cast<double>(initial_cash_raw);
  const double final = static_cast<double>(result.final_equity_raw);
  if (initial > 0.0) m.total_return = finite(final / initial - 1.0);

  // 交易统计：卖出笔即平仓笔，pnl_raw 已含双边费用。
  double gross_profit = 0.0;
  double gross_loss = 0.0;
  double total_notional = 0.0;
  for (const auto& t : result.trades) {
    total_notional += std::fabs(static_cast<double>(t.price_raw) *
                                static_cast<double>(t.quantity));
    if (t.buy) continue;
    ++m.trade_count;
    const double pnl = static_cast<double>(t.pnl_raw);
    if (pnl > 0.0) {
      ++m.win_count;
      gross_profit += pnl;
    } else if (pnl < 0.0) {
      ++m.loss_count;
      gross_loss += -pnl;
    }
  }
  if (m.trade_count > 0) m.win_rate = finite(static_cast<double>(m.win_count) / m.trade_count);
  if (gross_loss > 0.0) {
    m.profit_factor = finite(gross_profit / gross_loss);
    m.payoff_ratio = m.loss_count > 0
                         ? finite((gross_profit / m.win_count) / (gross_loss / m.loss_count))
                         : 0.0;
  }
  if (initial > 0.0) {
    m.turnover = finite(total_notional / initial);
    m.fee_ratio = finite(static_cast<double>(result.total_fee_raw) / initial);
  }

  // 年化：首末 equity 点的自然日跨度；跨度不足 1 天或权益非正时不年化。
  if (!result.equity_curve.empty()) {
    const double start_ns = static_cast<double>(result.equity_curve.front().ts);
    const double end_ns = static_cast<double>(result.equity_curve.back().ts);
    m.duration_days = std::max(0.0, (end_ns - start_ns) / 1e9 / 86400.0);
    if (m.duration_days >= 1.0 && initial > 0.0 && final > 0.0) {
      const double years = m.duration_days / 365.0;
      m.cagr = finite(std::pow(final / initial, 1.0 / years) - 1.0);
    }
  }
  return m;
}

bool write_metrics_json(const Metrics& m, const std::string& path) {
  std::ofstream out(path, std::ios::binary);
  if (!out) return false;
  const char* end_reason = m.ended_reason == EndReason::ArithmeticSaturated
                               ? "arithmetic_saturated"
                               : "end_of_feed";
  out << std::fixed << std::setprecision(8);
  out << "{\n"
      << "  \"schema_version\": 1,\n"
      << "  \"initial_equity\": " << yuan(m.initial_equity_raw) << ",\n"
      << "  \"final_equity\": " << yuan(m.final_equity_raw) << ",\n"
      << "  \"total_return\": " << m.total_return << ",\n"
      << "  \"cagr\": " << m.cagr << ",\n"
      << "  \"max_drawdown\": " << m.max_drawdown << ",\n"
      << "  \"trade_count\": " << m.trade_count << ",\n"
      << "  \"win_count\": " << m.win_count << ",\n"
      << "  \"loss_count\": " << m.loss_count << ",\n"
      << "  \"win_rate\": " << m.win_rate << ",\n"
      << "  \"profit_factor\": "
      << (m.profit_factor > 0.0 ? std::to_string(m.profit_factor) : "null") << ",\n"
      << "  \"payoff_ratio\": "
      << (m.payoff_ratio > 0.0 ? std::to_string(m.payoff_ratio) : "null") << ",\n"
      << "  \"turnover\": " << m.turnover << ",\n"
      << "  \"fee_ratio\": " << m.fee_ratio << ",\n"
      << "  \"duration_days\": " << m.duration_days << ",\n"
      << "  \"bars_processed\": " << m.bars_processed << ",\n"
      << "  \"invalid_bars\": " << m.invalid_bars << ",\n"
      << "  \"ended_reason\": \"" << end_reason << "\",\n"
      << "  \"termination_bar\": " << m.termination_bar << "\n"
      << "}\n";
  return static_cast<bool>(out);
}

bool write_equity_html(const BacktestResult& result, const std::string& path,
                       std::size_t max_points) {
  std::ofstream out(path, std::ios::binary);
  if (!out || result.equity_curve.empty()) return false;

  // 等距抽样：保证首尾入选项，点数超过上限时按步长取。极值点由绘图阶段
  // 计算 y 范围时使用全量数据，抽样只影响折线精细度。
  std::vector<std::size_t> idx;
  const std::size_t n = result.equity_curve.size();
  if (n <= max_points) {
    idx.resize(n);
    for (std::size_t i = 0; i < n; ++i) idx[i] = i;
  } else {
    const double step = static_cast<double>(n - 1) / static_cast<double>(max_points - 1);
    idx.reserve(max_points);
    for (std::size_t k = 0; k < max_points; ++k) {
      idx.push_back(static_cast<std::size_t>(std::lround(k * step)));
    }
    idx.back() = n - 1;
  }

  double min_eq = std::numeric_limits<double>::max();
  double max_eq = std::numeric_limits<double>::lowest();
  for (const auto& p : result.equity_curve) {
    const double v = static_cast<double>(p.equity_raw);
    min_eq = std::min(min_eq, v);
    max_eq = std::max(max_eq, v);
  }
  if (max_eq <= min_eq) max_eq = min_eq + 1.0;

  constexpr int width = 1000;
  constexpr int height = 400;
  constexpr int left = 90;
  constexpr int right = 20;
  constexpr int top = 30;
  constexpr int bottom = 50;
  const double plot_w = width - left - right;
  const double plot_h = height - top - bottom;

  std::ostringstream poly;
  for (std::size_t k = 0; k < idx.size(); ++k) {
    const auto& p = result.equity_curve[idx[k]];
    const double x = left + static_cast<double>(k) / (idx.size() - 1) * plot_w;
    const double y = top + plot_h - (static_cast<double>(p.equity_raw) - min_eq) /
                                        (max_eq - min_eq) * plot_h;
    if (k > 0) poly << ' ';
    poly << std::fixed << std::setprecision(1) << x << ',' << y;
  }

  const std::string first_ts = qft::storage::format_timestamp_ns(result.equity_curve.front().ts);
  const std::string last_ts = qft::storage::format_timestamp_ns(result.equity_curve.back().ts);
  const std::string title = result.ended_reason == EndReason::ArithmeticSaturated
                                ? "Equity (terminated: arithmetic saturated at bar " +
                                      std::to_string(result.termination_bar) + ")"
                                : "Equity (full feed)";

  out << "<!DOCTYPE html>\n<html lang=\"zh-CN\"><head><meta charset=\"utf-8\">\n"
      << "<title>" << json_escape(title) << "</title>\n"
      << "<style>body{font-family:system-ui,sans-serif;margin:24px;color:#222;background:#fff}"
      << "svg{background:#fafafa;border:1px solid #ddd}text{fill:#555;font-size:12px}"
      << ".meta{color:#666;font-size:13px;margin:8px 0}</style></head><body>\n"
      << "<h2>" << json_escape(title) << "</h2>\n"
      << "<div class=\"meta\">bars=" << result.bars_processed
      << " | points=" << idx.size()
      << " | " << first_ts << " -> " << last_ts << "</div>\n"
      << "<svg viewBox=\"0 0 " << width << ' ' << height << "\" width=\"" << width
      << "\" height=\"" << height << "\">\n";
  // 网格与刻度：4 条水平线。
  for (int i = 0; i <= 4; ++i) {
    const double y = top + plot_h * i / 4.0;
    const double v = max_eq - (max_eq - min_eq) * i / 4.0;
    out << "<line x1=\"" << left << "\" y1=\"" << y << "\" x2=\"" << (width - right)
        << "\" y2=\"" << y << "\" stroke=\"#e5e5e5\"/>\n"
        << "<text x=\"" << (left - 8) << "\" y=\"" << (y + 4) << "\" text-anchor=\"end\">"
        << yuan(static_cast<std::int64_t>(std::llround(v))) << "</text>\n";
  }
  out << "<polyline fill=\"none\" stroke=\"#c0392b\" stroke-width=\"1.5\" points=\""
      << poly.str() << "\"/>\n"
      << "<text x=\"" << left << "\" y=\"" << (height - 12) << "\">" << first_ts
      << "</text>\n"
      << "<text x=\"" << (width - right) << "\" y=\"" << (height - 12)
      << "\" text-anchor=\"end\">" << last_ts << "</text>\n"
      << "</svg>\n</body></html>\n";
  return static_cast<bool>(out);
}

}  // namespace qft::engine
