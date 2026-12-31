#include "qft/market/instrument.hpp"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <set>
#include <sstream>

namespace qft::market {

namespace {

core::Error err(core::Status code, const std::string& msg) {
  return core::make_error(code, msg, __FILE__, __LINE__);
}

std::string trim(std::string s) {
  while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front()))) s.erase(s.begin());
  while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back()))) s.pop_back();
  return s;
}

std::string lower(std::string s) {
  for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return s;
}

std::vector<std::string> split(const std::string& line, char sep) {
  std::vector<std::string> out;
  std::string cur;
  for (char c : line) {
    if (c == sep) {
      out.push_back(trim(cur));
      cur.clear();
    } else if (c != '"' && c != '\r') {
      cur.push_back(c);
    }
  }
  out.push_back(trim(cur));
  return out;
}

// days since 1970-01-01 (Howard Hinnant)
std::int64_t days_from_civil(int y, unsigned m, unsigned d) {
  y -= m <= 2;
  const std::int64_t era = (y >= 0 ? y : y - 399) / 400;
  const unsigned yoe = static_cast<unsigned>(y - era * 400);
  const unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
  const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
  return era * 146097 + static_cast<std::int64_t>(doe) - 719468;
}

void civil_from_days(std::int64_t z, int& y, unsigned& m, unsigned& d) {
  z += 719468;
  const std::int64_t era = (z >= 0 ? z : z - 146096) / 146097;
  const unsigned doe = static_cast<unsigned>(z - era * 146097);
  const unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
  const int yy = static_cast<int>(yoe) + static_cast<int>(era) * 400;
  const unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
  const unsigned mp = (5 * doy + 2) / 153;
  d = doy - (153 * mp + 2) / 5 + 1;
  m = mp + (mp < 10 ? 3 : -9);
  y = yy + (m <= 2);
}

std::int64_t ymd_to_int(int y, unsigned m, unsigned d) {
  return static_cast<std::int64_t>(y) * 10000 + static_cast<std::int64_t>(m) * 100 +
         static_cast<std::int64_t>(d);
}

void int_to_ymd(std::int64_t v, int& y, unsigned& m, unsigned& d) {
  y = static_cast<int>(v / 10000);
  m = static_cast<unsigned>((v / 100) % 100);
  d = static_cast<unsigned>(v % 100);
}

bool parse_ymd(const std::string& text, std::int64_t& out) {
  std::string digits;
  for (char c : text) {
    if (std::isdigit(static_cast<unsigned char>(c))) digits.push_back(c);
  }
  if (digits.size() != 8) return false;
  out = std::stoll(digits);
  int y = 0;
  unsigned m = 0, d = 0;
  int_to_ymd(out, y, m, d);
  if (y < 1990 || y > 2100 || m < 1 || m > 12 || d < 1 || d > 31) return false;
  return true;
}

bool parse_hhmm(const std::string& text, int& minutes) {
  std::string t = trim(text);
  if (t.empty()) return false;
  const std::size_t colon = t.find(':');
  if (colon == std::string::npos) return false;
  try {
    const int hh = std::stoi(t.substr(0, colon));
    const int mm = std::stoi(t.substr(colon + 1));
    if (hh < 0 || hh > 24 || mm < 0 || mm > 59) return false;
    minutes = hh * 60 + mm;
    return true;
  } catch (const std::exception&) {
    return false;
  }
}

bool parse_sessions(const std::string& text, std::vector<TradingSession>& out) {
  out.clear();
  std::stringstream ss(text);
  std::string item;
  while (std::getline(ss, item, ';')) {
    item = trim(item);
    if (item.empty()) continue;
    const std::size_t dash = item.find('-');
    if (dash == std::string::npos) return false;
    int start = 0, end = 0;
    if (!parse_hhmm(item.substr(0, dash), start) || !parse_hhmm(item.substr(dash + 1), end)) {
      return false;
    }
    if (start == end) return false;
    out.push_back(TradingSession{start, end});
  }
  return !out.empty();
}

std::int64_t beijing_minutes_and_day(core::Timestamp ts, std::int64_t& day) {
  const std::int64_t secs = ts / 1'000'000'000LL + 8 * 3600;
  const std::int64_t days = (secs >= 0 ? secs : secs - 86399) / 86400;
  const std::int64_t rem = secs - days * 86400;
  int y = 0;
  unsigned m = 0, d = 0;
  civil_from_days(days, y, m, d);
  day = ymd_to_int(y, m, d);
  return rem / 60;
}

std::vector<std::string> read_csv_line(std::ifstream& in) {
  std::string line;
  if (!std::getline(in, line)) return {};
  if (line.size() >= 3 && static_cast<unsigned char>(line[0]) == 0xEF &&
      static_cast<unsigned char>(line[1]) == 0xBB && static_cast<unsigned char>(line[2]) == 0xBF) {
    line.erase(0, 3);
  }
  return split(line, ',');
}

}  // namespace

std::string normalize_symbol(const std::string& raw) {
  std::string s = lower(trim(raw));
  std::string digits;
  std::string suffix;
  for (char c : s) {
    if (std::isdigit(static_cast<unsigned char>(c))) {
      digits.push_back(c);
    } else if (std::isalpha(static_cast<unsigned char>(c))) {
      suffix.push_back(c);
    }
  }
  if (digits.size() != 6) return {};
  if (suffix == "sh" || suffix == "ss") return "sh" + digits;
  if (suffix == "sz") return "sz" + digits;
  if (suffix == "bj") return "bj" + digits;
  const char first = digits.front();
  if (digits.rfind("92", 0) == 0) return "bj" + digits;  // 北交所 920xxx 新代码段
  if (first == '6' || first == '5' || first == '9') return "sh" + digits;
  if (first == '0' || first == '1' || first == '2' || first == '3') return "sz" + digits;
  if (first == '4' || first == '8') return "bj" + digits;
  return {};
}

std::int64_t shift_yyyymmdd(std::int64_t yyyymmdd, int delta_days) {
  int y = 0;
  unsigned m = 0, d = 0;
  int_to_ymd(yyyymmdd, y, m, d);
  const std::int64_t days = days_from_civil(y, m, d) + delta_days;
  civil_from_days(days, y, m, d);
  return ymd_to_int(y, m, d);
}

int weekday_of(std::int64_t yyyymmdd) {
  int y = 0;
  unsigned m = 0, d = 0;
  int_to_ymd(yyyymmdd, y, m, d);
  // 1970-01-01 是周四；返回 0=周日 ... 6=周六。
  const std::int64_t days = days_from_civil(y, m, d);
  return static_cast<int>((days + 4) % 7 + 7) % 7;
}

core::Result<InstrumentRegistry> InstrumentRegistry::load_csv(const std::string& path) {
  std::ifstream in(path, std::ios::binary);
  if (!in) {
    return core::Result<InstrumentRegistry>::fail(
        err(core::Status::io_error, "无法读取合约元数据文件: " + path));
  }
  auto header = read_csv_line(in);
  if (header.empty()) {
    return core::Result<InstrumentRegistry>::fail(
        err(core::Status::invalid_argument, "合约元数据文件为空: " + path));
  }
  std::map<std::string, std::size_t> idx;
  for (std::size_t i = 0; i < header.size(); ++i) idx[lower(trim(header[i]))] = i;
  for (const char* required :
       {"code", "exchange", "name", "product", "multiplier", "tick_size", "lot_size", "sessions"}) {
    if (idx.find(required) == idx.end()) {
      return core::Result<InstrumentRegistry>::fail(err(
          core::Status::invalid_argument,
          "合约元数据缺少表头列 " + std::string(required) + ": " + path));
    }
  }
  const std::size_t max_idx = idx.size() > 0 ? header.size() : 0;
  auto get = [&](const std::vector<std::string>& cols, const char* name) -> std::string {
    const auto it = idx.find(name);
    if (it == idx.end() || it->second >= cols.size() || it->second >= max_idx) return {};
    return cols[it->second];
  };

  InstrumentRegistry reg;
  std::string line;
  std::size_t line_no = 1;
  while (std::getline(in, line)) {
    ++line_no;
    const auto cols = split(line, ',');
    if (cols.empty() || (cols.size() == 1 && cols[0].empty()) || cols[0][0] == '#') continue;
    Instrument inst;
    const std::string code_raw = get(cols, "code");
    inst.code = normalize_symbol(code_raw);
    if (inst.code.empty()) {
      return core::Result<InstrumentRegistry>::fail(
          err(core::Status::invalid_argument,
              path + ":" + std::to_string(line_no) + " 合约代码非法: " + code_raw));
    }
    inst.exchange = get(cols, "exchange");
    inst.name = get(cols, "name");
    inst.product = get(cols, "product");
    inst.industry = trim(get(cols, "industry"));
    const std::string cap_text = trim(get(cols, "market_cap"));
    if (!cap_text.empty()) {
      char* end = nullptr;
      const double cap = std::strtod(cap_text.c_str(), &end);
      if (end == cap_text.c_str() || *end != '\0' || cap < 0.0) {
        return core::Result<InstrumentRegistry>::fail(
            err(core::Status::invalid_argument,
                path + ":" + std::to_string(line_no) + " market_cap 非法: " + cap_text));
      }
      inst.market_cap_yi = cap;
    }
    try {
      inst.multiplier = std::stoll(get(cols, "multiplier"));
      inst.lot_size = std::stoll(get(cols, "lot_size"));
    } catch (const std::exception&) {
      return core::Result<InstrumentRegistry>::fail(
          err(core::Status::invalid_argument,
              path + ":" + std::to_string(line_no) + " multiplier/lot_size 不是整数"));
    }
    const auto tick = core::Decimal::parse(get(cols, "tick_size"));
    if (!tick.has_value() || tick->raw() <= 0) {
      return core::Result<InstrumentRegistry>::fail(
          err(core::Status::invalid_argument,
              path + ":" + std::to_string(line_no) + " tick_size 非法: " + get(cols, "tick_size")));
    }
    inst.tick_size = core::Price{*tick};
    if (inst.multiplier <= 0 || inst.lot_size <= 0) {
      return core::Result<InstrumentRegistry>::fail(
          err(core::Status::invalid_argument,
              path + ":" + std::to_string(line_no) + " multiplier/lot_size 必须为正"));
    }
    const std::string list = get(cols, "list_date");
    const std::string delist = get(cols, "delist_date");
    if (!list.empty() && list != "0" && !parse_ymd(list, inst.list_date)) {
      return core::Result<InstrumentRegistry>::fail(
          err(core::Status::invalid_argument,
              path + ":" + std::to_string(line_no) + " list_date 非法: " + list));
    }
    if (!delist.empty() && delist != "0" && !parse_ymd(delist, inst.delist_date)) {
      return core::Result<InstrumentRegistry>::fail(
          err(core::Status::invalid_argument,
              path + ":" + std::to_string(line_no) + " delist_date 非法: " + delist));
    }
    if (!parse_sessions(get(cols, "sessions"), inst.sessions)) {
      return core::Result<InstrumentRegistry>::fail(
          err(core::Status::invalid_argument,
              path + ":" + std::to_string(line_no) + " sessions 非法: " + get(cols, "sessions")));
    }
    if (reg.items_.find(inst.code) != reg.items_.end()) {
      return core::Result<InstrumentRegistry>::fail(
          err(core::Status::invalid_argument,
              path + ":" + std::to_string(line_no) + " 合约重复: " + inst.code));
    }
    reg.items_.emplace(inst.code, std::move(inst));
  }
  if (reg.items_.empty()) {
    return core::Result<InstrumentRegistry>::fail(
        err(core::Status::invalid_argument, "合约元数据文件没有有效记录: " + path));
  }
  return core::Result<InstrumentRegistry>::ok(std::move(reg));
}

const Instrument* InstrumentRegistry::find(const std::string& code) const {
  const auto it = items_.find(code);
  return it == items_.end() ? nullptr : &it->second;
}

core::Result<Instrument> InstrumentRegistry::require(const std::string& code) const {
  const auto* found = find(code);
  if (found == nullptr) {
    return core::Result<Instrument>::fail(
        err(core::Status::invalid_argument, "合约元数据缺失: " + code));
  }
  return core::Result<Instrument>::ok(*found);
}

core::Result<TradingCalendar> TradingCalendar::load_csv(const std::string& path) {
  std::ifstream in(path, std::ios::binary);
  if (!in) {
    return core::Result<TradingCalendar>::fail(
        err(core::Status::io_error, "无法读取节假日文件: " + path));
  }
  TradingCalendar cal;
  std::string line;
  std::size_t line_no = 0;
  while (std::getline(in, line)) {
    ++line_no;
    if (line_no == 1 && line.size() >= 3 && static_cast<unsigned char>(line[0]) == 0xEF) {
      line.erase(0, 3);
    }
    line = trim(line);
    if (line.empty() || line[0] == '#') continue;
    if (line_no == 1 && (line.find_first_of("0123456789") == std::string::npos)) continue;
    const std::string first = trim(split(line, ',')[0]);
    std::int64_t v = 0;
    if (!parse_ymd(first, v)) {
      return core::Result<TradingCalendar>::fail(err(
          core::Status::invalid_argument,
          path + ":" + std::to_string(line_no) + " 日期非法: " + first));
    }
    cal.add_holiday(v);
  }
  return core::Result<TradingCalendar>::ok(std::move(cal));
}

void TradingCalendar::add_holiday(std::int64_t yyyymmdd) { holidays_.push_back(yyyymmdd); }

bool TradingCalendar::is_trading_day(std::int64_t yyyymmdd) const {
  const int w = weekday_of(yyyymmdd);
  if (w == 0 || w == 6) return false;
  return std::find(holidays_.begin(), holidays_.end(), yyyymmdd) == holidays_.end();
}

std::string TradingCalendar::trading_day_of(core::Timestamp ts, const Instrument& inst) const {
  std::int64_t day = 0;
  const std::int64_t minute = beijing_minutes_and_day(ts, day);

  // 00:00 之后仍处于跨午夜夜盘的尾段：归属前一自然日发起的夜盘。
  bool prev_night_tail = false;
  for (const auto& s : inst.sessions) {
    if (s.crosses_midnight() && minute < s.end_min) {
      prev_night_tail = true;
      break;
    }
  }
  const std::int64_t session_date = prev_night_tail ? shift_yyyymmdd(day, -1) : day;

  bool in_session = false;
  bool is_night = false;
  for (const auto& s : inst.sessions) {
    if (s.crosses_midnight()) {
      if (minute >= s.start_min || minute < s.end_min) {
        in_session = true;
        is_night = true;
        break;
      }
    } else if (minute >= s.start_min && minute < s.end_min) {
      in_session = true;
      if (s.start_min >= 18 * 60) is_night = true;
      break;
    }
  }
  if (!in_session) return {};

  std::int64_t td = is_night ? shift_yyyymmdd(session_date, 1) : session_date;
  if (!is_night) {
    return is_trading_day(td) ? std::to_string(td) : std::string{};
  }
  for (int i = 0; i < 30; ++i) {
    if (is_trading_day(td)) return std::to_string(td);
    td = shift_yyyymmdd(td, 1);
  }
  return {};
}

bool TradingCalendar::is_open(core::Timestamp ts, const Instrument& inst) const {
  return !trading_day_of(ts, inst).empty();
}

}  // namespace qft::market
