#include "qft/core/time.hpp"

#include <charconv>
#include <chrono>
#include <cstdio>
#include <string>

namespace qft::core {

namespace {

using days = std::chrono::days;

std::chrono::year_month_day ymd_of(Timestamp ts) noexcept {
  return std::chrono::year_month_day{std::chrono::floor<days>(ts)};
}

bool is_weekend(const std::chrono::year_month_day& ymd) noexcept {
  const std::chrono::weekday wd{std::chrono::sys_days{ymd}};
  return wd == std::chrono::Saturday || wd == std::chrono::Sunday;
}

}  // namespace

std::string TradingDay::to_string() const noexcept {
  char buffer[16];
  std::snprintf(buffer, sizeof(buffer), "%04d-%02d-%02d",
                static_cast<int>(date.year()), static_cast<unsigned>(date.month()),
                static_cast<unsigned>(date.day()));
  return buffer;
}

Result<TradingDay> TradingDay::parse(std::string_view text) noexcept {
  if (text.size() != 10 || text[4] != '-' || text[7] != '-') {
    return Result<TradingDay>::fail(
        make_error(Status::config_parse_error, "交易日格式应为 YYYY-MM-DD"));
  }
  int year = 0;
  unsigned month = 0;
  unsigned day = 0;
  const auto read = [](std::string_view part, auto& out) noexcept {
    const char* begin = part.data();
    const char* end = begin + part.size();
    const auto result = std::from_chars(begin, end, out);
    return result.ec == std::errc{} && result.ptr == end;
  };
  if (!read(text.substr(0, 4), year) || !read(text.substr(5, 2), month) ||
      !read(text.substr(8, 2), day)) {
    return Result<TradingDay>::fail(make_error(Status::config_parse_error, "交易日包含非法数字"));
  }
  const std::chrono::year_month_day ymd{std::chrono::year{year}, std::chrono::month{month},
                                        std::chrono::day{day}};
  if (!ymd.ok()) {
    return Result<TradingDay>::fail(make_error(Status::config_parse_error, "交易日不存在"));
  }
  return TradingDay{ymd};
}

TradingDay trading_day_of(Timestamp ts, int cutover_hour, bool skip_weekends) noexcept {
  auto day = std::chrono::floor<days>(ts);
  const auto time = std::chrono::hh_mm_ss{ts - day};
  if (static_cast<int>(time.hours().count()) >= cutover_hour) {
    day += days{1};
  }
  if (skip_weekends) {
    while (is_weekend(std::chrono::year_month_day{day})) {
      day += days{1};
    }
  }
  return TradingDay{std::chrono::year_month_day{day}};
}

std::string to_iso8601(Timestamp ts) noexcept {
  const auto day = std::chrono::floor<days>(ts);
  const auto ymd = std::chrono::year_month_day{day};
  const auto time = std::chrono::hh_mm_ss{ts - day};
  char buffer[48];
  std::snprintf(buffer, sizeof(buffer), "%04d-%02d-%02dT%02d:%02d:%02d.%09lldZ",
                static_cast<int>(ymd.year()), static_cast<unsigned>(ymd.month()),
                static_cast<unsigned>(ymd.day()), static_cast<int>(time.hours().count()),
                static_cast<int>(time.minutes().count()), static_cast<int>(time.seconds().count()),
                static_cast<long long>(time.subseconds().count()));
  return buffer;
}

}  // namespace qft::core
