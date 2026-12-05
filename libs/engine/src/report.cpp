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
#include <vector>

namespace qft::engine {
namespace {

// 输出定点金额为元字符串（避免 JSON 里出现大整数精度问题）。
std::string yuan(std::int64_t raw) { return qft::core::Decimal::from_raw(raw).to_string(2); }

// 输出定点价格为 8 位小数字符串（交易明细用）。
std::string price8(std::int64_t raw) { return qft::core::Decimal::from_raw(raw).to_string(8); }

// 对 double 做有限性保护，NaN/Inf 一律写 0，保证 JSON 合法。
double finite(double v) { return std::isfinite(v) ? v : 0.0; }

std::string number(double v) {
  std::ostringstream os;
  os << std::fixed << std::setprecision(8) << finite(v);
  return os.str();
}

std::string nullable_number(double v, bool available) {
  return available ? number(v) : std::string("null");
}

// JSON/HTML 文本转义（本模块只写固定 key、固定文案与调用方传入的路径）。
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
      case '&': out += "&amp;"; break;
      case '<': out += "&lt;"; break;
      case '>': out += "&gt;"; break;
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
  m.lookahead_violations = result.lookahead_violations;
  m.expired_orders = result.expired_orders;
  m.expired_insufficient_cash = result.expired_insufficient_cash;
  m.expired_invalid_price = result.expired_invalid_price;
  m.expired_already_held = result.expired_already_held;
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
    // mul_fixed8 已把两个 1e-8 定点相乘再除回 1e-8，结果直接是金额 raw。
    total_notional += std::fabs(static_cast<double>(
        qft::core::mul_fixed8(t.price_raw, t.quantity_raw)));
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

  // 年化：首末 equity 点的自然日跨度；跨度不足 1 天、权益非正或定点溢出提前
  // 终止时不可年化。不可年化时写 null（而不是静默写 0），避免误导。
  if (!result.equity_curve.empty()) {
    const double start_ns = static_cast<double>(result.equity_curve.front().ts);
    const double end_ns = static_cast<double>(result.equity_curve.back().ts);
    m.duration_days = std::max(0.0, (end_ns - start_ns) / 1e9 / 86400.0);
    const bool terminated = result.ended_reason != EndReason::EndOfFeed ||
                            result.lookahead_violations > 0;
    if (!terminated && m.duration_days >= 1.0 && initial > 0.0 && final > 0.0) {
      const double years = m.duration_days / 365.0;
      m.cagr = finite(std::pow(final / initial, 1.0 / years) - 1.0);
      m.cagr_available = true;
    }
  }
  return m;
}

std::vector<MonthlyReturn> compute_monthly_returns(const BacktestResult& result,
                                                   std::int64_t initial_cash_raw) {
  std::vector<MonthlyReturn> months;
  if (result.equity_curve.empty()) return months;

  std::string current;
  MonthlyReturn cur;
  for (const auto& point : result.equity_curve) {
    const std::string month = qft::storage::format_timestamp_ns(point.ts).substr(0, 7);
    if (month != current) {
      if (!current.empty()) months.push_back(cur);
      current = month;
      cur = MonthlyReturn{
          .month = month,
          .begin_equity_raw = months.empty() ? initial_cash_raw : months.back().end_equity_raw,
          .end_equity_raw = point.equity_raw,
          .bars = 1};
    } else {
      cur.end_equity_raw = point.equity_raw;
      ++cur.bars;
    }
  }
  if (!current.empty()) months.push_back(cur);
  for (auto& m : months) {
    if (m.begin_equity_raw > 0) {
      m.ret = finite(static_cast<double>(m.end_equity_raw) /
                         static_cast<double>(m.begin_equity_raw) -
                     1.0);
    }
  }
  return months;
}

bool write_metrics_json(const Metrics& m, const std::string& path) {
  std::ofstream out(path, std::ios::binary);
  if (!out) return false;
  const char* end_reason =
      m.ended_reason == EndReason::ArithmeticSaturated
          ? "arithmetic_saturated"
          : (m.ended_reason == EndReason::LookaheadViolation
                 ? "lookahead_violation"
                 : (m.ended_reason == EndReason::InsufficientCash ? "insufficient_cash"
                                                                   : "end_of_feed"));
  const std::string cagr_note =
      m.cagr_available
          ? "null"
          : (m.ended_reason == EndReason::LookaheadViolation
                 ? "\"look-ahead violation: trades filled at or before signal ts; CAGR invalid\""
                 : (m.ended_reason == EndReason::InsufficientCash
                        ? "\"insufficient cash or quantity below step: trading stopped early; CAGR invalid\""
                        : "\"run terminated before full feed; CAGR is not meaningful\""));
  out << std::fixed << std::setprecision(8);
  out << "{\n"
      << "  \"schema_version\": 2,\n"
      << "  \"initial_equity\": " << yuan(m.initial_equity_raw) << ",\n"
      << "  \"final_equity\": " << yuan(m.final_equity_raw) << ",\n"
      << "  \"total_return\": " << number(m.total_return) << ",\n"
      << "  \"cagr\": " << nullable_number(m.cagr, m.cagr_available) << ",\n"
      << "  \"cagr_note\": " << cagr_note << ",\n"
      << "  \"max_drawdown\": " << number(m.max_drawdown) << ",\n"
      << "  \"trade_count\": " << m.trade_count << ",\n"
      << "  \"win_count\": " << m.win_count << ",\n"
      << "  \"loss_count\": " << m.loss_count << ",\n"
      << "  \"win_rate\": " << number(m.win_rate) << ",\n"
      << "  \"profit_factor\": "
      << (m.profit_factor > 0.0 ? number(m.profit_factor) : "null") << ",\n"
      << "  \"payoff_ratio\": "
      << (m.payoff_ratio > 0.0 ? number(m.payoff_ratio) : "null") << ",\n"
      << "  \"turnover\": " << number(m.turnover) << ",\n"
      << "  \"fee_ratio\": " << number(m.fee_ratio) << ",\n"
      << "  \"duration_days\": " << number(m.duration_days) << ",\n"
      << "  \"bars_processed\": " << m.bars_processed << ",\n"
      << "  \"invalid_bars\": " << m.invalid_bars << ",\n"
      << "  \"lookahead_violations\": " << m.lookahead_violations << ",\n"
      << "  \"expired_orders\": " << m.expired_orders << ",\n"
      << "  \"expired_insufficient_cash\": " << m.expired_insufficient_cash << ",\n"
      << "  \"expired_invalid_price\": " << m.expired_invalid_price << ",\n"
      << "  \"expired_already_held\": " << m.expired_already_held << ",\n"
      << "  \"ended_reason\": \"" << end_reason << "\",\n"
      << "  \"termination_bar\": " << m.termination_bar << "\n"
      << "}\n";
  return static_cast<bool>(out);
}

bool write_trades_csv(const BacktestResult& result, const std::string& path) {
  std::ofstream out(path, std::ios::binary);
  if (!out) return false;
  out << "signal_bar,signal_ts,fill_bar,fill_ts,side,quantity,price,fee,pnl,entry_price,slippage\n";
  // quantity 为 1e-8 定点数量（8 位小数），不是整数手数。
  for (const auto& t : result.trades) {
    out << t.signal_bar << ','
        << qft::storage::format_timestamp_ns(t.signal_ts) << ','
        << t.fill_bar << ','
        << qft::storage::format_timestamp_ns(t.ts) << ','
        << (t.buy ? "buy" : "sell") << ','
        << price8(t.quantity_raw) << ','
        << price8(t.price_raw) << ','
        << price8(t.fee_raw) << ','
        << price8(t.pnl_raw) << ','
        << price8(t.entry_price_raw) << ','
        << price8(t.slippage_raw) << '\n';
  }
  return static_cast<bool>(out);
}

bool write_equity_html(const BacktestResult& result, const std::string& path,
                       std::size_t max_points) {
  std::ofstream out(path, std::ios::binary);
  if (!out || result.equity_curve.empty()) return false;

  const std::size_t n = result.equity_curve.size();
  if (max_points == 0) max_points = 1;

  // 等距抽样：保证首尾入选项，点数超过上限时按步长取。
  std::vector<std::size_t> idx;
  if (n <= max_points) {
    idx.resize(n);
    for (std::size_t i = 0; i < n; ++i) idx[i] = i;
  } else if (max_points == 1) {
    idx.push_back(n - 1);
  } else {
    const double step = static_cast<double>(n - 1) / static_cast<double>(max_points - 1);
    idx.reserve(max_points);
    for (std::size_t k = 0; k < max_points; ++k) {
      idx.push_back(static_cast<std::size_t>(std::lround(k * step)));
    }
    idx.back() = n - 1;
  }

  // 同周期 buy & hold：期初全额买入并持有到期末，用同一 mark 价格序列估值。
  std::vector<double> buy_hold(n, 0.0);
  const double initial = static_cast<double>(result.initial_cash_raw);
  const double base_price = result.mark_prices.empty() ? 0.0
                                                       : static_cast<double>(result.mark_prices.front());
  if (initial > 0.0 && base_price > 0.0 && result.mark_prices.size() == n) {
    for (std::size_t i = 0; i < n; ++i) {
      buy_hold[i] = initial * static_cast<double>(result.mark_prices[i]) / base_price;
    }
  } else {
    for (std::size_t i = 0; i < n; ++i) {
      buy_hold[i] = static_cast<double>(result.equity_curve[i].equity_raw);
    }
  }

  double min_eq = std::numeric_limits<double>::max();
  double max_eq = std::numeric_limits<double>::lowest();
  for (std::size_t i = 0; i < n; ++i) {
    const double v = static_cast<double>(result.equity_curve[i].equity_raw);
    min_eq = std::min(min_eq, std::min(v, buy_hold[i]));
    max_eq = std::max(max_eq, std::max(v, buy_hold[i]));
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
  const double denom = idx.size() > 1 ? static_cast<double>(idx.size() - 1) : 1.0;

  auto xy = [&](std::size_t sample, double value) {
    const double x = idx.size() > 1 ? left + static_cast<double>(sample) / denom * plot_w
                                    : left + plot_w / 2.0;
    const double y = top + plot_h - (value - min_eq) / (max_eq - min_eq) * plot_h;
    std::ostringstream os;
    os << std::fixed << std::setprecision(1) << x << ',' << y;
    return os.str();
  };

  std::ostringstream strategy_poly;
  std::ostringstream benchmark_poly;
  for (std::size_t k = 0; k < idx.size(); ++k) {
    const std::size_t i = idx[k];
    if (k > 0) {
      strategy_poly << ' ';
      benchmark_poly << ' ';
    }
    strategy_poly << xy(k, static_cast<double>(result.equity_curve[i].equity_raw));
    benchmark_poly << xy(k, buy_hold[i]);
  }

  const std::string first_ts = qft::storage::format_timestamp_ns(result.equity_curve.front().ts);
  const std::string last_ts = qft::storage::format_timestamp_ns(result.equity_curve.back().ts);
  std::string title = "Equity vs Buy & Hold (full feed)";
  if (result.ended_reason == EndReason::ArithmeticSaturated) {
    title = "Equity vs Buy & Hold (terminated: arithmetic saturated at bar " +
            std::to_string(result.termination_bar) + ")";
  } else if (result.ended_reason == EndReason::LookaheadViolation) {
    title = "Equity vs Buy & Hold (terminated: look-ahead violation at bar " +
            std::to_string(result.termination_bar) + ")";
  } else if (result.ended_reason == EndReason::InsufficientCash) {
    title = "Equity vs Buy & Hold (terminated: insufficient cash at bar " +
            std::to_string(result.termination_bar) + ")";
  }

  out << "<!DOCTYPE html>\n<html lang=\"zh-CN\"><head><meta charset=\"utf-8\">\n"
      << "<title>" << json_escape(title) << "</title>\n"
      << "<style>body{font-family:system-ui,sans-serif;margin:24px;color:#222;background:#fff}"
      << "svg{background:#fafafa;border:1px solid #ddd}text{fill:#555;font-size:12px}"
      << ".meta{color:#666;font-size:13px;margin:8px 0}"
      << ".legend{font-size:13px;margin:6px 0}.swatch{display:inline-block;width:18px;"
      << "height:3px;vertical-align:middle;margin-right:5px}"
      << ".strategy{background:#c0392b}.benchmark{background:#2980b9}"
      << ".monthly{border-collapse:collapse;font-size:13px;margin-top:18px}"
      << ".monthly th,.monthly td{border:1px solid #ddd;padding:4px 10px;text-align:right}"
      << ".monthly th{background:#f2f2f2}.up{color:#c0392b}.down{color:#1e8449}"
      << "</style></head><body>\n"
      << "<h2>" << json_escape(title) << "</h2>\n"
      << "<div class=\"meta\">bars=" << result.bars_processed
      << " | points=" << idx.size()
      << " | " << first_ts << " -> " << last_ts << "</div>\n"
      << "<div class=\"legend\"><span class=\"swatch strategy\"></span>策略"
      << "　<span class=\"swatch benchmark\"></span>buy &amp; hold</div>\n"
      << "<svg viewBox=\"0 0 " << width << ' ' << height << "\" width=\"" << width
      << "\" height=\"" << height << "\">\n";
  for (int i = 0; i <= 4; ++i) {
    const double y = top + plot_h * i / 4.0;
    const double v = max_eq - (max_eq - min_eq) * i / 4.0;
    out << "<line x1=\"" << left << "\" y1=\"" << y << "\" x2=\"" << (width - right)
        << "\" y2=\"" << y << "\" stroke=\"#e5e5e5\"/>\n"
        << "<text x=\"" << (left - 8) << "\" y=\"" << (y + 4) << "\" text-anchor=\"end\">"
        << yuan(static_cast<std::int64_t>(std::llround(v))) << "</text>\n";
  }
  out << "<polyline fill=\"none\" stroke=\"#2980b9\" stroke-width=\"1.2\" points=\""
      << benchmark_poly.str() << "\"/>\n"
      << "<polyline fill=\"none\" stroke=\"#c0392b\" stroke-width=\"1.5\" points=\""
      << strategy_poly.str() << "\"/>\n"
      << "<text x=\"" << left << "\" y=\"" << (height - 12) << "\">" << first_ts
      << "</text>\n"
      << "<text x=\"" << (width - right) << "\" y=\"" << (height - 12)
      << "\" text-anchor=\"end\">" << last_ts << "</text>\n"
      << "</svg>\n";

  // 月度收益表：首月期初=初始资金，之后每月期初=上月月末，逐月衔接不重不漏。
  const auto monthly = compute_monthly_returns(result, result.initial_cash_raw);
  if (!monthly.empty()) {
    out << "<h3>月度收益（UTC）</h3>\n"
        << "<table class=\"monthly\"><thead><tr><th>月份</th><th>期初权益</th>"
           "<th>期末权益</th><th>收益率</th><th>bars</th></tr></thead><tbody>\n";
    for (const auto& m : monthly) {
      std::ostringstream pct;
      pct << std::fixed << std::setprecision(2) << (m.ret * 100.0) << '%';
      out << "<tr><td>" << json_escape(m.month) << "</td><td>" << yuan(m.begin_equity_raw)
          << "</td><td>" << yuan(m.end_equity_raw) << "</td><td class=\""
          << (m.ret >= 0.0 ? "up" : "down") << "\">" << pct.str() << "</td><td>" << m.bars
          << "</td></tr>\n";
    }
    out << "</tbody></table>\n";
  }
  out << "</body></html>\n";
  return static_cast<bool>(out);
}

}  // namespace qft::engine
