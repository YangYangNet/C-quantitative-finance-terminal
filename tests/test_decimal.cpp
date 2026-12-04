#include <gtest/gtest.h>

#include <limits>

#include <qft/core/decimal.hpp>

using qft::core::Decimal;
using qft::core::mul_fixed8;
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

TEST(Decimal, MulFixed8LargePriceTimesFractionalQuantity) {
  // price_raw × qty_raw 必须走 128 位中间量：93796.35 × 2.13 = 199786.2255。
  const auto price = Decimal::parse("93796.35")->raw();
  const auto qty = Decimal::parse("2.13000000")->raw();
  const auto expected = Decimal::parse("199786.2255")->raw();
  EXPECT_EQ(mul_fixed8(price, qty), expected);
  EXPECT_EQ(mul_fixed8(-price, qty), -expected);
  EXPECT_EQ(mul_fixed8(price, 0), 0);
}

TEST(Decimal, MultiplyByRatio) {
  EXPECT_EQ(Decimal::parse("100.00")->mul_ratio(0.1).to_string(2), "10.00");
  EXPECT_EQ(Decimal::parse("10.00")->mul_ratio(0.015).to_string(2), "0.15");
}

// 回归：raw 已带 1e-8 标度，旧实现再乘 ratio*1e8 放大 1e16 倍后饱和，
// 任何 > 922 元的金额乘比率都会错成 922.33720369。
TEST(Decimal, MulRatioDoesNotSaturateOnLargeAmounts) {
  EXPECT_EQ(Decimal::parse("93796.35")->mul_ratio(1.0002).to_string(8), "93815.10927000");
  EXPECT_EQ(Decimal::parse("100.00")->mul_ratio(0.0005).to_string(8), "0.05000000");
  EXPECT_EQ(Decimal::parse("100.00")->mul_ratio(0.01).to_string(8), "1.00000000");
  EXPECT_EQ(Decimal::parse("115.112")->mul_ratio(0.0005).to_string(8), "0.05755600");
  // 仍保留饱和语义：极端比率超出 int64 时裁剪，不回绕。
  EXPECT_EQ(Decimal::parse("100.00")->mul_ratio(1e18).raw(),
            std::numeric_limits<std::int64_t>::max());
}

TEST(Decimal, NegateMinSaturatesWithDocumentedSignFlip) {
  // 饱和语义：-INT64_MIN = +2^63 超出范围，饱和到 max（负→正是预期行为）。
  const auto minimum = Decimal::from_raw(std::numeric_limits<std::int64_t>::min());
  EXPECT_EQ((-minimum).raw(), std::numeric_limits<std::int64_t>::max());
  EXPECT_EQ((-Decimal::parse("1.25").value()).raw(), -1'2500'0000LL);
}
