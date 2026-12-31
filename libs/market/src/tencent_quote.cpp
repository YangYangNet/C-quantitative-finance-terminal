#include "qft/market/tencent_quote.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <string>
#include <utility>

namespace qft::market {

namespace {

constexpr core::Timestamp kSecond = 1'000'000'000LL;
constexpr core::Timestamp kCstOffset = 8 * 3600 * kSecond;

bool is_digits(std::string_view s, std::size_t expected) noexcept {
  if (s.size() != expected) return false;
  for (char c : s) {
    if (c < '0' || c > '9') return false;
  }
  return true;
}

int to_int(std::string_view s) noexcept {
  int v = 0;
  for (char c : s) v = v * 10 + (c - '0');
  return v;
}

// Howard Hinnant 的 civil-from-days：无系统时钟、无时区库依赖。
std::int64_t days_from_civil(int y, unsigned m, unsigned d) noexcept {
  y -= m <= 2;
  const std::int64_t era = (y >= 0 ? y : y - 399) / 400;
  const unsigned yoe = static_cast<unsigned>(y - era * 400);
  const unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
  const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
  return era * 146097 + static_cast<std::int64_t>(doe) - 719468;
}

core::Timestamp align_beijing(core::Timestamp ts, Timeframe tf) noexcept {
  const core::Timestamp cst = ts + kCstOffset;
  if (tf == Timeframe::d1) {
    const core::Timestamp day = timeframe_ns(Timeframe::d1);
    return (cst / day) * day - kCstOffset;
  }
  const core::Timestamp step = timeframe_ns(tf);
  return (cst / step) * step - kCstOffset;
}

std::vector<std::string_view> split(std::string_view text, char sep) {
  std::vector<std::string_view> out;
  std::size_t pos = 0;
  while (true) {
    const std::size_t next = text.find(sep, pos);
    if (next == std::string_view::npos) {
      out.push_back(text.substr(pos));
      break;
    }
    out.push_back(text.substr(pos, next - pos));
    pos = next + 1;
  }
  return out;
}

core::Result<core::Price> parse_price(std::string_view s, std::string_view symbol, int index) {
  auto v = core::Decimal::parse(s);
  if (!v.has_value()) {
    return core::Result<core::Price>::fail(
        core::make_error(core::Status::market_data_error,
                         std::string(symbol) + " 字段[" + std::to_string(index) + "] 价格非法: " +
                             std::string(s),
                         __FILE__, __LINE__));
  }
  return core::Result<core::Price>::ok(core::Price{*v});
}

core::Result<std::int64_t> parse_lots(std::string_view s, std::string_view symbol, int index) {
  if (s.empty()) {
    return core::Result<std::int64_t>::fail(core::make_error(
        core::Status::market_data_error,
        std::string(symbol) + " 字段[" + std::to_string(index) + "] 成交量为空",
        __FILE__, __LINE__));
  }
  for (char c : s) {
    if (c < '0' || c > '9') {
      return core::Result<std::int64_t>::fail(core::make_error(
          core::Status::market_data_error,
          std::string(symbol) + " 字段[" + std::to_string(index) + "] 成交量非法",
          __FILE__, __LINE__));
    }
  }
  return core::Result<std::int64_t>::ok(std::strtoll(std::string(s).c_str(), nullptr, 10));
}

}  // namespace

core::Result<core::Timestamp> parse_cst_timestamp(std::string_view text) {
  if (!is_digits(text, 14)) {
    return core::Result<core::Timestamp>::fail(core::make_error(
        core::Status::market_data_error, "行情时间戳不是 14 位数字", __FILE__, __LINE__));
  }
  const int year = to_int(text.substr(0, 4));
  const unsigned month = static_cast<unsigned>(to_int(text.substr(4, 2)));
  const unsigned day = static_cast<unsigned>(to_int(text.substr(6, 2)));
  const int hour = to_int(text.substr(8, 2));
  const int minute = to_int(text.substr(10, 2));
  const int second = to_int(text.substr(12, 2));
  if (month < 1 || month > 12 || day < 1 || day > 31 || hour > 23 || minute > 59 || second > 59) {
    return core::Result<core::Timestamp>::fail(core::make_error(
        core::Status::market_data_error, "行情时间戳范围非法", __FILE__, __LINE__));
  }
  const std::int64_t days = days_from_civil(year, month, day);
  const std::int64_t secs = days * 86400 + hour * 3600 + minute * 60 + second - 8 * 3600;
  return core::Result<core::Timestamp>::ok(secs * kSecond);
}

core::Result<std::vector<Quote>> parse_tencent_quotes(std::string_view payload) {
  std::vector<Quote> quotes;
  for (auto record : split(payload, ';')) {
    while (!record.empty() &&
           (record.front() == '\r' || record.front() == '\n' || record.front() == ' ')) {
      record.remove_prefix(1);
    }
    while (!record.empty() &&
           (record.back() == '\r' || record.back() == '\n' || record.back() == ' ')) {
      record.remove_suffix(1);
    }
    if (record.empty()) continue;
    const std::size_t eq = record.find('=');
    if (eq == std::string_view::npos || record.substr(0, 2) != "v_") {
      return core::Result<std::vector<Quote>>::fail(core::make_error(
          core::Status::market_data_error, "行情记录缺少 v_ 前缀或等号", __FILE__, __LINE__));
    }
    const std::string symbol(record.substr(2, eq - 2));
    std::string_view body = record.substr(eq + 1);
    while (!body.empty() && (body.front() == '"' || body.front() == '\r' || body.front() == '\n')) {
      body.remove_prefix(1);
    }
    while (!body.empty() && (body.back() == '"' || body.back() == '\r' || body.back() == '\n')) {
      body.remove_suffix(1);
    }
    const auto f = split(body, '~');
    if (f.size() < 38) {
      return core::Result<std::vector<Quote>>::fail(core::make_error(
          core::Status::market_data_error, symbol + " 行情字段不足 38 项", __FILE__, __LINE__));
    }

    auto ts = parse_cst_timestamp(f[30]);
    if (!ts.has_value()) return core::Result<std::vector<Quote>>::fail(ts.error());
    auto last = parse_price(f[3], symbol, 3);
    if (!last.has_value()) return core::Result<std::vector<Quote>>::fail(last.error());
    auto prev_close = parse_price(f[4], symbol, 4);
    if (!prev_close.has_value()) return core::Result<std::vector<Quote>>::fail(prev_close.error());
    auto open = parse_price(f[5], symbol, 5);
    if (!open.has_value()) return core::Result<std::vector<Quote>>::fail(open.error());
    auto high = parse_price(f[33], symbol, 33);
    if (!high.has_value()) return core::Result<std::vector<Quote>>::fail(high.error());
    auto low = parse_price(f[34], symbol, 34);
    if (!low.has_value()) return core::Result<std::vector<Quote>>::fail(low.error());
    auto lots = parse_lots(f[36], symbol, 36);
    if (!lots.has_value()) return core::Result<std::vector<Quote>>::fail(lots.error());
    auto turnover_wan = parse_price(f[37], symbol, 37);
    if (!turnover_wan.has_value()) return core::Result<std::vector<Quote>>::fail(turnover_wan.error());

    Quote q;
    q.ts = *ts;
    q.symbol = symbol;
    q.last = *last;
    q.prev_close = *prev_close;
    q.open = *open;
    q.high = *high;
    q.low = *low;
    q.volume_lots = *lots;
    // 成交额（万元）× 10000 超出 1e-8 定点 int64 可表示范围（约 922 亿元，指数成交额常见）
    // 时不静默截断：按饱和值保存并打 turnover_saturated 披露标记，价格/OHLC 仍有效。
    bool turnover_overflow = core::mul_overflows(turnover_wan->v.raw(), 10000);
    q.turnover = core::Money{turnover_wan->v.mul_integer(10000)};

    if (turnover_overflow) {
      q.quality |= static_cast<std::uint16_t>(QualityFlag::turnover_saturated);
    }

    if (q.last.v.raw() <= 0 || q.prev_close.v.raw() <= 0 || q.open.v.raw() <= 0 ||
        q.high.v < q.low.v || q.high.v < q.last.v || q.low.v > q.last.v ||
        q.high.v < q.open.v || q.low.v > q.open.v) {
      q.quality = static_cast<std::uint16_t>(QualityFlag::anomalous_jump);
    }
    quotes.push_back(std::move(q));
  }
  return core::Result<std::vector<Quote>>::ok(std::move(quotes));
}

QualityGate::QualityGate(core::Timestamp max_stale_ns, core::Timestamp max_gap_ns,
                         double max_jump_ratio)
    : max_stale_ns_(max_stale_ns),
      max_gap_ns_(max_gap_ns),
      max_jump_ratio_(max_jump_ratio) {}

Quote QualityGate::inspect(const Quote& q, core::Timestamp observed_ts) {
  Quote out = q;
  std::uint16_t flags = 0;

  if (observed_ts >= q.ts && observed_ts - q.ts > max_stale_ns_) {
    flags |= static_cast<std::uint16_t>(QualityFlag::stale);
  }
  if (q.quality != 0) {
    flags |= q.quality;
  }
  if (q.volume_lots <= 0) {
    flags |= static_cast<std::uint16_t>(QualityFlag::zero_volume);
  }

  auto& state = states_[q.symbol];
  if (state.seen) {
    if (q.ts == state.last_ts) {
      flags |= static_cast<std::uint16_t>(QualityFlag::duplicate);
    } else if (q.ts < state.last_ts) {
      flags |= static_cast<std::uint16_t>(QualityFlag::out_of_order);
    } else {
      if (q.ts - state.last_ts > max_gap_ns_) {
        flags |= static_cast<std::uint16_t>(QualityFlag::gap);
      }
      if (state.last_price.v.raw() > 0) {
        const double rel = std::abs(static_cast<double>(q.last.v.raw() - state.last_price.v.raw())) /
                           static_cast<double>(state.last_price.v.raw());
        if (rel > max_jump_ratio_) {
          flags |= static_cast<std::uint16_t>(QualityFlag::anomalous_jump);
        }
      }
      state.last_ts = q.ts;
      state.last_price = q.last;
    }
  } else {
    state.seen = true;
    state.last_ts = q.ts;
    state.last_price = q.last;
  }

  out.quality = flags;
  return out;
}

BarAggregator::BarAggregator(Timeframe tf) : tf_(tf) {}

std::vector<Bar> BarAggregator::on_quote(const Quote& q) {
  std::vector<Bar> closed;
  constexpr std::uint16_t kBlocking =
      static_cast<std::uint16_t>(QualityFlag::duplicate) |
      static_cast<std::uint16_t>(QualityFlag::out_of_order) |
      static_cast<std::uint16_t>(QualityFlag::stale) |
      static_cast<std::uint16_t>(QualityFlag::gap) |
      static_cast<std::uint16_t>(QualityFlag::anomalous_jump) |
      static_cast<std::uint16_t>(QualityFlag::zero_volume);
  if ((q.quality & kBlocking) != 0) return closed;

  auto& table = working_;
  const core::Timestamp period = align_beijing(q.ts, tf_);

  auto it = table.find(q.symbol);
  if (it != table.end() && it->second.bar.ts < period) {
    closed.push_back(it->second.bar);
    table.erase(it);
  }
  it = table.find(q.symbol);
  if (it == table.end()) {
    Bar bar;
    bar.ts = period;
    bar.symbol = q.symbol;
    // 快照的 high/low 是当日高低，不是本周期高低；分钟 Bar 只能用本次真实价构建。
    bar.open = q.last;
    bar.high = q.last;
    bar.low = q.last;
    bar.close = q.last;
    bar.volume_lots = 0;
    bar.quality = q.quality;
    table.emplace(q.symbol, Working{bar, q.volume_lots});
  } else {
    Working& w = it->second;
    w.bar.high = std::max(w.bar.high, q.last);
    w.bar.low = std::min(w.bar.low, q.last);
    w.bar.close = q.last;
    // 腾讯 [36] 是当日累计成交量，不能直接累加；用区间末减区间初。
    w.bar.volume_lots = std::max<std::int64_t>(0, q.volume_lots - w.first_volume);
    w.bar.quality |= q.quality;
  }
  return closed;
}

}  // namespace qft::market
