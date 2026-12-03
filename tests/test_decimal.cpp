#include <gtest/gtest.h>

#include <limits>

#include <qft/core/decimal.hpp>

using qft::core::Decimal;
using qft::core::Status;

TEST(Decimal, ParseAndRaw) {
  const auto value = Decimal::parse("3245.50");
  ASSERT_TRUE(value);
  EXPECT_EQ(value->raw(), 3245'5000'0000LL);
  EXPECT_EQ(value->to_string(2), "3245.50");
}

TEST(Decimal, ParseNegativeAndTrailingZeros) {
  const auto value = Decimal::parse("-0.0001");
  ASSERT_TRUE(value);
  EXPECT_EQ(value->raw(), -10'000LL);
  EXPECT_EQ(value->to_string(4), "-0.0001");
}

TEST(Decimal, RejectInvalidInput) {
  EXPECT_FALSE(Decimal::parse(""));
  EXPECT_FALSE(Decimal::parse("1.123456789"));
  EXPECT_FALSE(Decimal::parse("12abc"));
  EXPECT_EQ(Decimal::parse("bad").error().code, Status::config_parse_error);
}

TEST(Decimal, RoundHalfAwayFromZero) {
  EXPECT_EQ(Decimal::parse("1.235")->to_string(2), "1.24");
  EXPECT_EQ(Decimal::parse("-1.235")->to_string(2), "-1.24");
  EXPECT_EQ(Decimal::parse("1.234")->to_string(2), "1.23");
}

TEST(Decimal, SaturatedArithmetic) {
  const auto maximum = Decimal::from_raw(std::numeric_limits<std::int64_t>::max());
  EXPECT_EQ((maximum + Decimal::from_raw(1)).raw(),
            std::numeric_limits<std::int64_t>::max());
  EXPECT_EQ(maximum.mul_integer(2).raw(), std::numeric_limits<std::int64_t>::max());
}

TEST(Decimal, MultiplyByRatio) {
  EXPECT_EQ(Decimal::parse("100.00")->mul_ratio(0.1).to_string(2), "10.00");
  EXPECT_EQ(Decimal::parse("10.00")->mul_ratio(0.015).to_string(2), "0.15");
}
