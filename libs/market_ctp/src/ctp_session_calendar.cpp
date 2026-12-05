#include <qft/market_ctp/ctp_session_calendar.hpp>

#include <qft/storage/reference_data.hpp>

#include <chrono>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace qft::market_ctp {
namespace {

bool is_digit(char c) noexcept { return c >= '0' && c <= '9'; }

std::string to_dashed(std::string_view yyyymmdd) {
  if (yyyymmdd.size() != 8) return {};
  std::string out;
  out.reserve(10);
  out.append(yyyymmdd.substr(0, 4));
  out.push_back('-');
  out.append(yyyymmdd.substr(4, 2));
  out.push_back('-');
  out.append(yyyymmdd.substr(6, 2));
  return out;
}

// sessions_json 形如 [["09:00","11:30"],["13:30","15:00"],["21:00","02:30"]]。
// 这里只抽 "HH:MM" 成对组成窗口；不引入完整 JSON 依赖，也容忍字段顺序变化。
// 注意这是启发式扫描，且 M1 日历按 trade_date（交易日）存，墙钟的 ActionDay
// 是自然日：节假日前夜/凌晨跨日时两者会错位。覆盖不到时退回默认窗口，
// 宁可当活跃也不要误判 Idle 掩盖真实断线。
std::vector<CtpSessionWindow> parse_sessions(std::string_view json) {
  std::vector<std::string> times;
  for (std::size_t i = 0; i + 4 < json.size(); ++i) {
    if (!is_digit(json[i]) || !is_digit(json[i + 1]) || json[i + 2] != ':' ||
        !is_digit(json[i + 3]) || !is_digit(json[i + 4])) {
      continue;
    }
    const std::string value(json.substr(i, 5));
    if (value >= "00:00" && value <= "23:59") times.push_back(value);
    i += 4;
  }
  std::vector<CtpSessionWindow> windows;
  for (std::size_t i = 0; i + 1 < times.size(); i += 2) {
    windows.push_back({times[i], times[i + 1]});
  }
  return windows;
}

std::string two_digits(int value) {
  return std::string(value < 10 ? "0" : "") + std::to_string(value);
}

// 日历按 trade_date 存（YYYY-MM-DD），墙钟按自然日；凌晨归入前一交易日，
// 晚间夜盘归入后一交易日。两者只在自定义日历缺失当天条目时用一天邻域兜底。
std::string shifted_day(std::string_view dashed, int delta) {
  if (dashed.size() != 10) return {};
  const int year = std::stoi(std::string(dashed.substr(0, 4)));
  const int month = std::stoi(std::string(dashed.substr(5, 2)));
  const int day = std::stoi(std::string(dashed.substr(8, 2)));
  const auto date = std::chrono::year_month_day{
      std::chrono::year{year}, std::chrono::month{static_cast<unsigned>(month)},
      std::chrono::day{static_cast<unsigned>(day)}};
  const auto moved = std::chrono::sys_days{date} + std::chrono::days{delta};
  const auto ymd = std::chrono::year_month_day{moved};
  return std::to_string(static_cast<int>(ymd.year())) + "-" +
         two_digits(static_cast<int>(static_cast<unsigned>(ymd.month()))) + "-" +
         two_digits(static_cast<int>(static_cast<unsigned>(ymd.day())));
}

}  // namespace

CtpSessionCalendar::CtpSessionCalendar()
    : default_windows_({{"09:00", "11:30"}, {"13:30", "15:00"}, {"21:00", "02:30"}}) {}

qft::core::Result<CtpSessionCalendar> CtpSessionCalendar::from_storage(
    const std::filesystem::path& data_root, const std::string& exchange) {
  auto rows = qft::storage::load_calendar(data_root, exchange);
  if (!rows) {
    return qft::core::Result<CtpSessionCalendar>::fail(rows.error());
  }
  CtpSessionCalendar calendar;
  for (const auto& row : *rows) {
    const auto windows = parse_sessions(row.sessions_json);
    if (!windows.empty()) calendar.windows_by_day_[row.trade_date] = windows;
  }
  return qft::core::Result<CtpSessionCalendar>::ok(std::move(calendar));
}

bool CtpSessionCalendar::is_active(std::string_view action_day,
                                   std::string_view update_time) const noexcept {
  const auto day = to_dashed(action_day);
  auto found = windows_by_day_.find(day);
  const std::string now = update_time.size() >= 5 ? std::string(update_time.substr(0, 5))
                                                  : std::string();
  if (found == windows_by_day_.end() && !windows_by_day_.empty()) {
    // ActionDay（自然日）与 trade_date（交易日）跨日错位时，只在相邻一天找。
    const auto neighbor = now < "06:00" ? shifted_day(day, -1)
                                        : (now >= "20:00" ? shifted_day(day, 1) : std::string{});
    if (!neighbor.empty()) found = windows_by_day_.find(neighbor);
  }
  const auto& windows = found == windows_by_day_.end() ? default_windows_ : found->second;
  if (windows.empty() || now.empty()) return true;  // 未覆盖时宁可当活跃
  for (const auto& window : windows) {
    if (window.start <= window.end) {
      if (now >= window.start && now <= window.end) return true;
    } else if (now >= window.start || now <= window.end) {
      return true;  // 夜盘跨午夜
    }
  }
  return false;
}

bool CtpSessionCalendar::is_active_at(std::chrono::system_clock::time_point now) const noexcept {
  // 中国期货统一用 Asia/Shanghai（UTC+8，无夏令时）；CTP 的 UpdateTime 也是这个时区。
  const auto shifted = now + std::chrono::hours(8);
  const auto day = std::chrono::floor<std::chrono::days>(shifted);
  const auto ymd = std::chrono::year_month_day{day};
  const auto tod =
      std::chrono::hh_mm_ss<std::chrono::seconds>{std::chrono::floor<std::chrono::seconds>(shifted - day)};
  const std::string action_day =
      std::to_string(static_cast<int>(ymd.year())) + "-" +
      two_digits(static_cast<int>(static_cast<unsigned>(ymd.month()))) + "-" +
      two_digits(static_cast<int>(static_cast<unsigned>(ymd.day())));
  // is_active 接收 YYYYMMDD；直接去掉分隔符。
  std::string compact;
  compact.reserve(8);
  for (const char c : action_day) {
    if (c != '-') compact.push_back(c);
  }
  const std::string hhmmss = two_digits(static_cast<int>(tod.hours().count())) + ":" +
                             two_digits(static_cast<int>(tod.minutes().count())) + ":" +
                             two_digits(static_cast<int>(tod.seconds().count()));
  return is_active(compact, hhmmss);
}

}  // namespace qft::market_ctp
