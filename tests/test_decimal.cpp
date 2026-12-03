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
  // 价格解析错误有独立错误码，不再复用配置错误码。
  EXPECT_EQ(Decimal::parse("bad").error().code, Status::numeric_parse_error);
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

TEST(Decimal, NegateMinSaturatesWithDocumentedSignFlip) {
  // 饱和语义：-INT64_MIN = +2^63 超出范围，饱和到 max（负→正是预期行为）。
  const auto minimum = Decimal::from_raw(std::numeric_limits<std::int64_t>::min());
  EXPECT_EQ((-minimum).raw(), std::numeric_limits<std::int64_t>::max());
  EXPECT_EQ((-Decimal::parse("1.25").value()).raw(), -1'2500'0000LL);
}
