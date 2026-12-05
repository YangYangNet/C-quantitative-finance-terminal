#include <qft/market/binance.hpp>

#include <qft/core/decimal.hpp>

#include <algorithm>
#include <cctype>
#include <charconv>
#include <limits>
#include <string>

namespace qft::market {
namespace {

std::optional<std::int64_t> parse_int(std::string_view text) {
  std::int64_t value = 0;
  const auto [end, ec] = std::from_chars(text.data(), text.data() + text.size(), value);
  if (ec != std::errc{} || end != text.data() + text.size()) return std::nullopt;
  return value;
}

std::optional<std::int64_t> parse_raw(std::string_view text) {
  const auto parsed = qft::core::Decimal::parse(text);
  if (!parsed) return std::nullopt;
  return parsed->raw();
}

// 用户常按 Binance 文档写全名（btcusdt@bookTicker），而这里会自动补 symbol。
// 只剥掉"纯字母数字@"前缀；!miniTicker@arr 这类跨 symbol 流保持原样。
std::string normalize_stream(std::string_view stream) {
  const auto at = stream.find('@');
  if (at == std::string_view::npos) return std::string(stream);
  const auto prefix = stream.substr(0, at);
  if (!prefix.empty() &&
      std::all_of(prefix.begin(), prefix.end(), [](char c) {
        return std::isalnum(static_cast<unsigned char>(c)) != 0;
      })) {
    return std::string(stream.substr(at + 1));
  }
  return std::string(stream);
}

}  // namespace

std::string websocket_url(const BinanceConfig& config) {
  std::string symbol = config.symbol;
  std::transform(symbol.begin(), symbol.end(), symbol.begin(), [](char c) {
    return static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  });
  if (config.streams.empty()) return config.base_url;
  if (config.streams.size() == 1) {
    return config.base_url + "/" + symbol + "@" + normalize_stream(config.streams.front());
  }
  std::string base = config.base_url;
  if (base.size() > 3 && base.compare(base.size() - 3, 3, "/ws") == 0) base.resize(base.size() - 3);
  std::string url = base + "/stream?streams=";
  for (std::size_t i = 0; i < config.streams.size(); ++i) {
    if (i != 0) url += '/';
    url += symbol + "@" + normalize_stream(config.streams[i]);
  }
  return url;
}

std::optional<std::string_view> json_field(std::string_view json, std::string_view key) {
  std::string needle = "\"";
  needle.append(key);
  needle.push_back('"');
  const auto pos = json.find(needle);
  if (pos == std::string_view::npos) return std::nullopt;
  auto cursor = pos + needle.size();
  while (cursor < json.size() && std::isspace(static_cast<unsigned char>(json[cursor]))) ++cursor;
  if (cursor >= json.size() || json[cursor] != ':') return std::nullopt;
  ++cursor;
  while (cursor < json.size() && std::isspace(static_cast<unsigned char>(json[cursor]))) ++cursor;
  if (cursor >= json.size()) return std::nullopt;
  if (json[cursor] == '"') {
    const auto start = cursor + 1;
    const auto end = json.find('"', start);
    if (end == std::string_view::npos) return std::nullopt;
    const auto value = json.substr(start, end - start);
    if (value.find('\\') != std::string_view::npos) return std::nullopt;
    return value;
  }
  const auto start = cursor;
  while (cursor < json.size() && json[cursor] != ',' && json[cursor] != '}' &&
         !std::isspace(static_cast<unsigned char>(json[cursor]))) {
    ++cursor;
  }
  return json.substr(start, cursor - start);
}

// 取嵌套对象（如 kline 的 "k":{...}）。不依赖完整 JSON 解析器，但会做括号配对，
// 避免把对象外的同名字段误当成 k 内字段。
std::optional<std::string_view> nested_object(std::string_view json, std::string_view key) {
  std::string needle = "\"";
  needle.append(key);
  needle.push_back('"');
  const auto pos = json.find(needle);
  if (pos == std::string_view::npos) return std::nullopt;
  auto cursor = pos + needle.size();
  while (cursor < json.size() && json[cursor] != ':') ++cursor;
  if (cursor >= json.size()) return std::nullopt;
  ++cursor;
  while (cursor < json.size() && std::isspace(static_cast<unsigned char>(json[cursor]))) ++cursor;
  if (cursor >= json.size() || json[cursor] != '{') return std::nullopt;
  const auto start = cursor + 1;
  int depth = 1;
  bool in_string = false;
  for (; cursor + 1 < json.size(); ++cursor) {
    const char ch = json[cursor + 1];
    if (ch == '"') in_string = !in_string;
    if (in_string) continue;
    if (ch == '{') ++depth;
    if (ch == '}') {
      --depth;
      if (depth == 0) return json.substr(start, cursor + 1 - start);
    }
  }
  return std::nullopt;
}

std::optional<std::int64_t> interval_ms(std::string_view text) {
  if (text.size() < 2) return std::nullopt;
  const auto count = parse_int(text.substr(0, text.size() - 1));
  if (!count || *count <= 0) return std::nullopt;
  std::int64_t unit_ms = 0;
  switch (text.back()) {
    case 's': unit_ms = 1000; break;
    case 'm': unit_ms = 60'000; break;
    case 'h': unit_ms = 3'600'000; break;
    case 'd': unit_ms = 86'400'000; break;
    case 'w': unit_ms = 604'800'000; break;
    default: return std::nullopt;
  }
  return qft::core::saturated_mul(*count, unit_ms);
}

bool is_kline_event(std::string_view json) {
  const auto event = json_field(json, "e");
  return event && *event == "kline";
}

bool is_agg_trade_event(std::string_view json) {
  const auto event = json_field(json, "e");
  return event && *event == "aggTrade";
}

std::optional<AggTradeRow> parse_agg_trade(std::string_view json, std::string* error) {
  const auto fail = [&](const char* why) -> std::optional<AggTradeRow> {
    if (error) *error = why;
    return std::nullopt;
  };
  if (!is_agg_trade_event(json)) return fail("not an aggTrade event");
  const auto event_ms = json_field(json, "E");
  const auto trade_ms = json_field(json, "T");
  const auto symbol = json_field(json, "s");
  const auto id_field = json_field(json, "a");
  const auto price_field = json_field(json, "p");
  const auto qty_field = json_field(json, "q");
  const auto maker_field = json_field(json, "m");
  if (!event_ms || !trade_ms || !symbol || symbol->empty() || !id_field || !price_field ||
      !qty_field || !maker_field) {
    return fail("missing aggTrade field");
  }
  const auto e = parse_int(*event_ms);
  const auto t = parse_int(*trade_ms);
  const auto id = parse_int(*id_field);
  const auto price = parse_raw(*price_field);
  const auto qty = parse_raw(*qty_field);
  if (!e || !t || *e <= 0 || *t <= 0 || !id || *id < 0) return fail("invalid aggTrade number");
  if (!price || !qty || *price <= 0 || *qty <= 0) return fail("invalid aggTrade price/qty");
  if (*maker_field != "true" && *maker_field != "false") return fail("invalid m");
  AggTradeRow row;
  row.ts = qft::core::saturated_mul(*t, 1'000'000LL);
  row.event_ts = qft::core::saturated_mul(*e, 1'000'000LL);
  row.symbol = std::string(*symbol);
  row.trade_id = *id;
  row.price = *price;
  row.qty = *qty;
  row.buyer_maker = *maker_field == "true";
  return row;
}

std::optional<KlineRow> parse_kline(std::string_view json, std::string* error) {
  const auto fail = [&](const char* why) -> std::optional<KlineRow> {
    if (error) *error = why;
    return std::nullopt;
  };
  if (!is_kline_event(json)) return fail("not a kline event");
  const auto k = nested_object(json, "k");
  if (!k) return fail("missing k object");
  const auto event_field = json_field(json, "E");
  const auto event_ms = event_field ? parse_int(*event_field) : std::nullopt;
  if (!event_ms || *event_ms <= 0) return fail("missing/invalid E");
  const auto symbol = json_field(json, "s");
  if (!symbol || symbol->empty()) return fail("missing s");
  const auto open_field = json_field(*k, "t");
  const auto close_field = json_field(*k, "T");
  const auto open_ms = open_field ? parse_int(*open_field) : std::nullopt;
  const auto close_ms = close_field ? parse_int(*close_field) : std::nullopt;
  const auto interval_field = json_field(*k, "i");
  if (!open_ms || !close_ms || *close_ms <= *open_ms) return fail("invalid t/T");
  if (!interval_field) return fail("missing i");
  const auto step = interval_ms(*interval_field);
  if (!step) return fail("invalid interval");

  const auto read_decimal = [&](const char* key) -> std::optional<std::int64_t> {
    const auto field = json_field(*k, key);
    return field ? parse_raw(*field) : std::nullopt;
  };
  const auto open = read_decimal("o");
  const auto high = read_decimal("h");
  const auto low = read_decimal("l");
  const auto close = read_decimal("c");
  const auto volume = read_decimal("v");
  const auto turnover = read_decimal("q");
  if (!open || !high || !low || !close || !volume || !turnover) return fail("invalid kline decimal");
  if (*open <= 0 || *high <= 0 || *low <= 0 || *close <= 0 || *volume < 0 || *turnover < 0) {
    return fail("non-positive kline price or negative volume");
  }
  if (*high < *open || *high < *close || *high < *low || *low > *open || *low > *close) {
    return fail("inconsistent OHLC");
  }
  const auto is_closed = json_field(*k, "x");
  if (!is_closed || (*is_closed != "true" && *is_closed != "false")) return fail("missing x");

  KlineRow row;
  row.ts = qft::core::saturated_mul(*open_ms, 1'000'000LL);
  row.close_ts = row.ts + qft::core::saturated_mul(*step, 1'000'000LL);
  row.event_ts = qft::core::saturated_mul(*event_ms, 1'000'000LL);
  row.symbol = std::string(*symbol);
  row.interval = std::string(*interval_field);
  row.open = *open;
  row.high = *high;
  row.low = *low;
  row.close = *close;
  row.volume = *volume;
  row.turnover = *turnover;
  row.closed = *is_closed == "true";
  return row;
}

std::optional<MarketTick> parse_book_ticker(std::string_view json, std::string* error) {
  const auto fail = [&](const char* why) -> std::optional<MarketTick> {
    if (error) *error = why;
    return std::nullopt;
  };
  const auto ms_field = json_field(json, "E");
  const auto event_ms = ms_field ? parse_int(*ms_field) : std::nullopt;
  if (!event_ms || *event_ms <= 0) return fail("missing/invalid E");
  const auto symbol = json_field(json, "s");
  if (!symbol || symbol->empty()) return fail("missing s");
  const auto bid = json_field(json, "b");
  const auto bid_qty = json_field(json, "B");
  const auto ask = json_field(json, "a");
  const auto ask_qty = json_field(json, "A");
  if (!bid || !bid_qty || !ask || !ask_qty) return fail("missing b/B/a/A");

  const auto bid_raw = parse_raw(*bid);
  const auto bid_qty_raw = parse_raw(*bid_qty);
  const auto ask_raw = parse_raw(*ask);
  const auto ask_qty_raw = parse_raw(*ask_qty);
  if (!bid_raw || !bid_qty_raw || !ask_raw || !ask_qty_raw) return fail("invalid decimal");
  if (*bid_raw <= 0 || *ask_raw <= 0 || *bid_qty_raw < 0 || *ask_qty_raw < 0) {
    return fail("non-positive price or negative qty");
  }
  if (*bid_raw >= *ask_raw) return fail("crossed book");

  MarketTick tick;
  tick.ts = qft::core::saturated_mul(*event_ms, 1'000'000LL);  // ms -> UTC ns
  tick.symbol = std::string(*symbol);
  tick.bid_price_raw = *bid_raw;
  tick.bid_qty_raw = *bid_qty_raw;
  tick.ask_price_raw = *ask_raw;
  tick.ask_qty_raw = *ask_qty_raw;
  return tick;
}

}  // namespace qft::market
