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
  const Timestamp evening = std::chrono::sys_days{2026y / 12 / 3} + 21h;
  EXPECT_EQ(trading_day_of(evening).to_string(), "2026-12-04");
  const Timestamp morning = std::chrono::sys_days{2026y / 12 / 3} + 10h;
  EXPECT_EQ(trading_day_of(morning).to_string(), "2026-12-03");
}

TEST(Time, NightSessionSkipsWeekend) {
  // 2026-12-04 是周五；21:00 夜盘归属下周一 12-07。
  const Timestamp friday_night = std::chrono::sys_days{2026y / 12 / 4} + 21h;
  EXPECT_EQ(trading_day_of(friday_night).to_string(), "2026-12-07");
}
