#include <gtest/gtest.h>

#include <limits>

#include "qft/core/decimal.hpp"
#include "qft/core/types.hpp"

using namespace qft::core;

TEST(Decimal, ParseAndFormat) {
  const auto d = Decimal::parse("1564.01");
  ASSERT_TRUE(d.has_value());
  EXPECT_EQ(d->raw(), 156401000000LL);
  EXPECT_EQ(d->to_string(2), "1564.01");
  EXPECT_EQ(d->to_string(0), "1564");

  const auto neg = Decimal::parse("-0.00000001");
  ASSERT_TRUE(neg.has_value());
  EXPECT_EQ(neg->raw(), -1);
  EXPECT_EQ(neg->to_string(8), "-0.00000001");
}

TEST(Decimal, RejectsInvalidInput) {
  EXPECT_FALSE(Decimal::parse("").has_value());
  EXPECT_FALSE(Decimal::parse("1.234567890").has_value());
  EXPECT_FALSE(Decimal::parse("12a.3").has_value());
  EXPECT_FALSE(Decimal::parse("-").has_value());
  EXPECT_EQ(Decimal::parse("1.23X").error().code, Status::numeric_parse_error);
}

TEST(Decimal, MulFixed8UsesWideIntermediate) {
  clear_arithmetic_overflow();
  const auto a = Decimal::parse("1564.01");
  const auto b = Decimal::parse("0.001");
  ASSERT_TRUE(a.has_value() && b.has_value());
  EXPECT_EQ(mul_fixed8(a->raw(), b->raw()), Decimal::parse("1.56401")->raw());
  EXPECT_FALSE(arithmetic_overflow());

  // 中间量 a*b 远超 int64，但结果在范围内时不截断。
  const auto c = Decimal::parse("1000000.00");
  const auto d = Decimal::parse("0.00000001");
  ASSERT_TRUE(c.has_value() && d.has_value());
  EXPECT_EQ(mul_fixed8(c->raw(), d->raw()), Decimal::parse("0.01")->raw());
  EXPECT_FALSE(arithmetic_overflow());

  // 真正越界时饱和并置标志。
  clear_arithmetic_overflow();
  const auto huge = Decimal::parse("100000000");
  ASSERT_TRUE(huge.has_value());
  EXPECT_EQ(mul_fixed8(huge->raw(), huge->raw()),
            std::numeric_limits<std::int64_t>::max());
  EXPECT_TRUE(arithmetic_overflow());
}

TEST(Types, PriceTimesQtyIsFixedPoint) {
  const auto p = Decimal::parse("1564.01");
  ASSERT_TRUE(p.has_value());
  const Money m = Price{*p} * Qty{100};
  EXPECT_EQ(to_string(m, 2), "156401.00");
}

TEST(Decimal, SaturatedAddSub) {
  EXPECT_EQ(saturated_add(std::numeric_limits<std::int64_t>::max(), 1),
            std::numeric_limits<std::int64_t>::max());
  EXPECT_EQ(saturated_sub(std::numeric_limits<std::int64_t>::min(), 1),
            std::numeric_limits<std::int64_t>::min());
}
