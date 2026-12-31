#include <gtest/gtest.h>

#include "qft/core/clock.hpp"

using namespace qft::core;

TEST(LogicClock, MonotonicAndSequenced) {
  LogicClock clock;
  EXPECT_EQ(clock.now(), 0);
  EXPECT_EQ(clock.sequence(), 0);

  ASSERT_TRUE(clock.advance(1'700'000'000'000'000'000LL).has_value());
  EXPECT_EQ(clock.now(), 1'700'000'000'000'000'000LL);
  EXPECT_EQ(clock.sequence(), 1);

  // 同一时间戳允许多个事件，靠 sequence 稳定排序。
  ASSERT_TRUE(clock.advance(1'700'000'000'000'000'000LL).has_value());
  EXPECT_EQ(clock.sequence(), 2);

  ASSERT_TRUE(clock.advance(1'700'000'000'000'000'001LL).has_value());
  EXPECT_EQ(clock.now(), 1'700'000'000'000'000'001LL);
  EXPECT_EQ(clock.sequence(), 3);

  const auto bad = clock.advance(1'699'999'999'999'999'999LL);
  ASSERT_FALSE(bad.has_value());
  EXPECT_EQ(bad.error().code, Status::invalid_argument);
  EXPECT_EQ(clock.now(), 1'700'000'000'000'000'001LL);
  EXPECT_EQ(clock.sequence(), 3);
}
