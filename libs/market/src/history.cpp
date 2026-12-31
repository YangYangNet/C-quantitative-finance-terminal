#include "qft/market/history.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdint>
#include <string_view>
#include <utility>
#include <vector>

#include "qft/market/http_feed.hpp"
#include "qft/market/tencent_quote.hpp"

namespace qft::market {

namespace {

void skip_ws(std::string_view s, std::size_t& pos) {
  while (pos < s.size() &&
         (s[pos] == ' ' || s[pos] == '\n' || s[pos] == '\r' || s[pos] == '\t')) {
    ++pos;
  }
}

// 跳过任意 JSON 值（对象/数组/字符串/标量），用于忽略 K 线行里的附加字段。
void skip_value(std::string_view s, std::size_t& pos) {
  skip_ws(s, pos);
  if (pos >= s.size()) return;
  const char c = s[pos];
  if (c == '"') {
    ++pos;
    while (pos < s.size()) {
      if (s[pos] == '\\') {
        pos += 2;
        continue;
      }
      if (s[pos] == '"') {
        ++pos;
        return;
      }
      ++pos;
    }
    return;
  }
  if (c == '{' || c == '[') {
    const char close = c == '{' ? '}' : ']';
    int depth = 0;
    while (pos < s.size()) {
      if (s[pos] == '"') {
        skip_value(s, pos);
        continue;
      }
      if (s[pos] == c) ++depth;
      if (s[pos] == close) {
        --depth;
        ++pos;
        if (depth == 0) return;
        continue;
      }
      ++pos;
    }
    return;
  }
  while (pos < s.size() && s[pos] != ',' && s[pos] != ']' && s[pos] != '}' && s[pos] != ' ' &&
         s[pos] != '\n' && s[pos] != '\r' && s[pos] != '\t') {
    ++pos;
  }
}

// 读一个标量字符串（去引号与简单转义）；非标量返回空串并跳过。
std::string read_scalar(std::string_view s, std::size_t& pos) {
  skip_ws(s, pos);
  if (pos >= s.size()) return {};
  if (s[pos] == '"') {
    ++pos;
    std::string out;
    while (pos < s.size()) {
      const char c = s[pos];
      if (c == '\\' && pos + 1 < s.size()) {
        out.push_back(s[pos + 1]);
        pos += 2;
        continue;
      }
      if (c == '"') {
        ++pos;
        break;
      }
      out.push_back(c);
      ++pos;
    }
    return out;
  }
  if (s[pos] == '{' || s[pos] == '[') {
    skip_value(s, pos);
    return {};
  }
  const std::size_t start = pos;
  while (pos < s.size() && s[pos] != ',' && s[pos] != ']' && s[pos] != '}' && s[pos] != ' ' &&
         s[pos] != '\n' && s[pos] != '\r' && s[pos] != '\t') {
    ++pos;
  }
  return std::string(s.substr(start, pos - start));
}

// 找到 "data" 之后的 "<key>":[ 并解析出二维数组的每行前 6 列。
core::Result<std::vector<std::vector<std::string>>> parse_rows(std::string_view payload,
                                                              std::string_view key) {
  const std::size_t data_pos = payload.find("\"data\"");
  if (data_pos == std::string_view::npos) {
    return core::Result<std::vector<std::vector<std::string>>>::fail(core::make_error(
        core::Status::market_data_error, "历史 K 线响应缺少 data 字段", __FILE__, __LINE__));
  }
  const std::string token = "\"" + std::string(key) + "\"";
  std::size_t pos = payload.find(token, data_pos);
  if (pos == std::string_view::npos) {
    return core::Result<std::vector<std::vector<std::string>>>::fail(core::make_error(
        core::Status::market_data_error, "历史 K 线响应缺少数组 " + std::string(key), __FILE__,
        __LINE__));
  }
  pos += token.size();
  skip_ws(payload, pos);
  if (pos >= payload.size() || payload[pos] != ':') {
    return core::Result<std::vector<std::vector<std::string>>>::fail(core::make_error(
        core::Status::market_data_error, "历史 K 线响应格式异常", __FILE__, __LINE__));
  }
  ++pos;
  skip_ws(payload, pos);
  if (pos >= payload.size() || payload[pos] != '[') {
    return core::Result<std::vector<std::vector<std::string>>>::fail(core::make_error(
        core::Status::market_data_error, "历史 K 线数组起始非法", __FILE__, __LINE__));
  }
  ++pos;
  std::vector<std::vector<std::string>> rows;
  while (pos < payload.size()) {
    skip_ws(payload, pos);
    if (pos >= payload.size()) break;
    if (payload[pos] == ']') {
      ++pos;
      break;
    }
    if (payload[pos] == ',') {
      ++pos;
      continue;
    }
    if (payload[pos] != '[') {
      skip_value(payload, pos);
      continue;
    }
    ++pos;
    std::vector<std::string> row;
    while (pos < payload.size()) {
      skip_ws(payload, pos);
      if (pos >= payload.size()) break;
      if (payload[pos] == ']') {
        ++pos;
        break;
      }
      if (payload[pos] == ',') {
        ++pos;
        continue;
      }
      row.push_back(read_scalar(payload, pos));
    }
    if (row.size() >= 6) rows.push_back(std::move(row));
  }
  return core::Result<std::vector<std::vector<std::string>>>::ok(std::move(rows));
}

core::Result<core::Timestamp> parse_kline_label(const std::string& label, Timeframe tf) {
  if (tf == Timeframe::d1) {
    std::string digits;
    for (char c : label) {
      if (c == '-') continue;
      if (c < '0' || c > '9') {
        return core::Result<core::Timestamp>::fail(core::make_error(
            core::Status::market_data_error, "日线日期非法: " + label, __FILE__, __LINE__));
      }
      digits.push_back(c);
    }
    if (digits.size() != 8) {
      return core::Result<core::Timestamp>::fail(core::make_error(
          core::Status::market_data_error, "日线日期非法: " + label, __FILE__, __LINE__));
    }
    return parse_cst_timestamp(digits + "000000");
  }
  if (label.size() != 12) {
    return core::Result<core::Timestamp>::fail(core::make_error(
        core::Status::market_data_error, "分钟 K 线时间非法: " + label, __FILE__, __LINE__));
  }
  for (char c : label) {
    if (c < '0' || c > '9') {
      return core::Result<core::Timestamp>::fail(core::make_error(
          core::Status::market_data_error, "分钟 K 线时间非法: " + label, __FILE__, __LINE__));
    }
  }
  return parse_cst_timestamp(label + "00");
}

std::int64_t parse_lots(const std::string& text) {
  std::int64_t value = 0;
  bool seen = false;
  for (char c : text) {
    if (c < '0' || c > '9') break;
    seen = true;
    value = value * 10 + (c - '0');
  }
  return seen ? value : 0;
}

}  // namespace

core::Result<std::vector<Bar>> parse_tencent_kline(const std::string& payload,
                                                   const std::string& symbol, Timeframe tf,
                                                   core::Timestamp now_ts) {
  const std::string_view key = tf == Timeframe::d1 ? "day"
                                : tf == Timeframe::m1 ? "m1"
                                : tf == Timeframe::m5 ? "m5"
                                : tf == Timeframe::m15 ? "m15"
                                                       : "m60";
  auto rows = parse_rows(payload, key);
  if (!rows.has_value()) {
    return core::Result<std::vector<Bar>>::fail(rows.error());
  }

  std::vector<Bar> bars;
  bars.reserve(rows->size());
  const core::Timestamp step = timeframe_ns(tf);
  for (const auto& row : *rows) {
    const auto instant = parse_kline_label(row[0], tf);
    if (!instant.has_value()) continue;  // 单行异常跳过，不影响其余历史
    const auto open = core::Decimal::parse(row[1]);
    const auto close = core::Decimal::parse(row[2]);
    const auto high = core::Decimal::parse(row[3]);
    const auto low = core::Decimal::parse(row[4]);
    if (!open.has_value() || !close.has_value() || !high.has_value() || !low.has_value()) {
      continue;
    }
    if (open->raw() <= 0 || close->raw() <= 0 || high->raw() <= 0 || low->raw() <= 0) continue;

    // 行时间戳是周期结束时刻（日线为交易日）：尚未结束的正在形成 Bar 不进入历史。
    core::Timestamp bar_start = 0;
    if (tf == Timeframe::d1) {
      bar_start = *instant;
      if (bar_start + step > now_ts) continue;
    } else {
      if (*instant > now_ts) continue;
      bar_start = *instant - step;
    }

    Bar bar;
    bar.ts = bar_start;
    bar.symbol = symbol;
    bar.open = core::Price{*open};
    bar.high = core::Price{*high};
    bar.low = core::Price{*low};
    bar.close = core::Price{*close};
    bar.volume_lots = parse_lots(row[5]);
    bar.quality = 0;
    bars.push_back(std::move(bar));
  }

  std::stable_sort(bars.begin(), bars.end(),
                   [](const Bar& a, const Bar& b) { return a.ts < b.ts; });
  // 同一时间戳只保留最后一条（防行情源重复返回）。
  std::vector<Bar> deduped;
  deduped.reserve(bars.size());
  for (auto& b : bars) {
    if (!deduped.empty() && deduped.back().ts == b.ts) {
      deduped.back() = std::move(b);
    } else {
      deduped.push_back(std::move(b));
    }
  }
  return core::Result<std::vector<Bar>>::ok(std::move(deduped));
}

core::Result<std::vector<Bar>> fetch_tencent_history(const std::string& symbol, Timeframe tf,
                                                     int limit) {
  if (symbol.empty()) {
    return core::Result<std::vector<Bar>>::fail(core::make_error(
        core::Status::invalid_argument, "symbol 不得为空", __FILE__, __LINE__));
  }
  const int clamped = std::clamp(limit, 1, 640);
  std::wstring path;
  if (tf == Timeframe::d1) {
    path = L"/appstock/app/fqkline/get?param=";
    path += std::wstring(symbol.begin(), symbol.end());
    path += L",day,,," + std::to_wstring(clamped) + L",";
  } else {
    const std::string code = tf == Timeframe::m1 ? "m1"
                             : tf == Timeframe::m5 ? "m5"
                             : tf == Timeframe::m15 ? "m15"
                                                    : "m60";
    path = L"/appstock/app/kline/mkline?param=";
    path += std::wstring(symbol.begin(), symbol.end());
    path += L",";
    path += std::wstring(code.begin(), code.end());
    path += L",," + std::to_wstring(clamped);
  }
  std::int64_t latency_ms = 0;
  auto payload = detail::http_get(L"ifzq.gtimg.cn", path, latency_ms);
  if (!payload.has_value()) {
    return core::Result<std::vector<Bar>>::fail(payload.error());
  }
  const core::Timestamp now =
      static_cast<core::Timestamp>(std::chrono::duration_cast<std::chrono::nanoseconds>(
                                       std::chrono::system_clock::now().time_since_epoch())
                                       .count());
  return parse_tencent_kline(*payload, symbol, tf, now);
}

}  // namespace qft::market
