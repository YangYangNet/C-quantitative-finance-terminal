#include "qft/core/time.hpp"

#include <algorithm>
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

bool is_holiday(const TradingCalendar& cal, const std::chrono::year_month_day& ymd) noexcept {
  const TradingDay candidate{ymd};
  return std::find(cal.holidays.begin(), cal.holidays.end(), candidate) != cal.holidays.end();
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

TradingDay trading_day_of(Timestamp ts, const TradingCalendar& cal,
                          const Instrument& inst) noexcept {
  // ts 是 UTC；先换算成交易所本地墙上时间，再判断夜盘切换点。
  // 21:00 CST = 13:00 UTC，直接拿 UTC 小时数比较会把夜盘归错交易日。
  const Timestamp local = ts + cal.utc_offset;
  const int cutover = inst.cutover_hour_override >= 0 ? inst.cutover_hour_override
                                                      : cal.cutover_hour;
  auto day = std::chrono::floor<days>(local);
  const auto time = std::chrono::hh_mm_ss{local - day};
  if (static_cast<int>(time.hours().count()) >= cutover) {
    day += days{1};
  }
  // 周末与节假日顺延：休市日的成交归入下一个开市交易日。
  while ((cal.skip_weekends && is_weekend(std::chrono::year_month_day{day})) ||
         is_holiday(cal, std::chrono::year_month_day{day})) {
    day += days{1};
  }
  return TradingDay{std::chrono::year_month_day{day}};
}

TradingDay trading_day_of(Timestamp ts) noexcept {
  static const TradingCalendar kDefaultCalendar{};
  return trading_day_of(ts, kDefaultCalendar, Instrument{});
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
