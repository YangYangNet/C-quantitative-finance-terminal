#include <qft/market_ctp/ctp_session_calendar.hpp>

#include <qft/storage/reference_data.hpp>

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
  const auto found = windows_by_day_.find(day);
  const auto& windows = found == windows_by_day_.end() ? default_windows_ : found->second;
  if (windows.empty() || update_time.size() < 5) return true;  // 未覆盖时宁可当活跃
  const std::string now(update_time.substr(0, 5));
  for (const auto& window : windows) {
    if (window.start <= window.end) {
      if (now >= window.start && now <= window.end) return true;
    } else if (now >= window.start || now <= window.end) {
      return true;  // 夜盘跨午夜
    }
  }
  return false;
}

}  // namespace qft::market_ctp
