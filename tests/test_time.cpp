#include <gtest/gtest.h>

#include <chrono>

#include <qft/core/time.hpp>

using namespace qft::core;
using namespace std::chrono_literals;

TEST(Time, Iso8601) {
  const Timestamp ts = std::chrono::sys_days{2026y / 12 / 3} + 14h + 4min + 56s;
  EXPECT_EQ(to_iso8601(ts).substr(0, 19), "2026-12-03T14:04:56");
}

TEST(Time, TradingDayParseAndFormat) {
  const auto day = TradingDay::parse("2026-12-03");
  ASSERT_TRUE(day);
  EXPECT_EQ(day->to_string(), "2026-12-03");
  EXPECT_FALSE(TradingDay::parse("2026-13-01"));
}

TEST(Time, NightSessionBelongsToNextDay) {
  // 21:00 CST = 13:00 UTC。旧实现把 UTC 当本地时间，13 点 < 21 不切换，会归错日。
  const Timestamp evening = std::chrono::sys_days{2026y / 12 / 3} + 13h;
  EXPECT_EQ(trading_day_of(evening).to_string(), "2026-12-04");
  // 白天 10:00 CST = 02:00 UTC，仍归当日。
  const Timestamp morning = std::chrono::sys_days{2026y / 12 / 3} + 2h;
  EXPECT_EQ(trading_day_of(morning).to_string(), "2026-12-03");
}

TEST(Time, NightSessionSkipsWeekend) {
  // 2026-12-04 是周五；21:00 CST = 13:00 UTC，夜盘归属下周一 12-07。
  const Timestamp friday_night = std::chrono::sys_days{2026y / 12 / 4} + 13h;
  EXPECT_EQ(trading_day_of(friday_night).to_string(), "2026-12-07");
}

TEST(Time, CalendarHolidayAndInstrumentOverride) {
  const auto holiday = TradingDay::parse("2026-12-07");
  ASSERT_TRUE(holiday);
  TradingCalendar cal;
  cal.holidays.push_back(*holiday);  // 周一休市，顺延到 12-08
  const Timestamp friday_night = std::chrono::sys_days{2026y / 12 / 4} + 13h;
  EXPECT_EQ(trading_day_of(friday_night, cal).to_string(), "2026-12-08");

  // 品种专属切换点：15:00 CST 起算（= 07:00 UTC），12:00 UTC（20:00 CST）归次日。
  Instrument inst;
  inst.cutover_hour_override = 15;
  const Timestamp evening = std::chrono::sys_days{2026y / 12 / 3} + 12h;
  EXPECT_EQ(trading_day_of(evening, TradingCalendar{}, inst).to_string(), "2026-12-04");
}

TEST(Time, NonChinaTimezone) {
  // UTC+0 交易所：21:00 UTC 才切换；13:00 UTC 仍归当日。
  TradingCalendar utc_cal;
  utc_cal.utc_offset = std::chrono::minutes{0};
  EXPECT_EQ(trading_day_of(std::chrono::sys_days{2026y / 12 / 3} + 13h, utc_cal).to_string(),
            "2026-12-03");
  EXPECT_EQ(trading_day_of(std::chrono::sys_days{2026y / 12 / 3} + 21h, utc_cal).to_string(),
            "2026-12-04");
}
