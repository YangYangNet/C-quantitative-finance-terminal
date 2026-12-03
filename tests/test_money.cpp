#include <gtest/gtest.h>

#include <limits>
#include <type_traits>

#include <qft/core/money.hpp>

using namespace qft::core;

// 编译期强类型不变量：Price/Money/Qty 不能互转，跨类型相加不可编译。
static_assert(!std::is_convertible_v<Price, Money>);
static_assert(!std::is_convertible_v<Money, Price>);
static_assert(!std::is_convertible_v<Qty, Price>);
static_assert(!std::is_constructible_v<Money, Price>);
template <class A, class B>
concept AddableWith = requires(A a, B b) { a + b; };
static_assert(!AddableWith<Price, Money>);
static_assert(!AddableWith<Qty, Money>);
static_assert(AddableWith<Money, Money>);

TEST(Money, PriceTimesQty) {
  const Money value = price_from_raw(3245'5000'0000LL) * Qty{3};
  EXPECT_EQ(value.v.raw(), 9736'5000'0000LL);
  EXPECT_EQ(to_string(value, 2), "9736.50");
}

TEST(Money, StrongTypesRemainSeparateAtRuntime) {
  // 编译期断言见文件顶部；这里只验证同类型运算仍正确。
  EXPECT_EQ(price_from_raw(100) + price_from_raw(50), price_from_raw(150));
  EXPECT_EQ(Qty{7} - Qty{2}, Qty{5});
}

TEST(Money, FeeUsesRatio) {
  const Money fee = money_from_raw(100'0000'0000LL) * 0.001;
  EXPECT_EQ(to_string(fee, 4), "0.1000");
}

TEST(Money, SaturationOnOverflowSetsErrorFlag) {
  clear_arithmetic_overflow();
  const Money huge = price_from_raw(9'0000'0000'0000'0000LL) * Qty{1000};
  EXPECT_EQ(huge.v.raw(), std::numeric_limits<std::int64_t>::max());
  EXPECT_TRUE(arithmetic_overflow());

  clear_arithmetic_overflow();
  EXPECT_FALSE(arithmetic_overflow());
  const Money normal = price_from_raw(100) * Qty{2};
  EXPECT_EQ(normal.v.raw(), 200);
  EXPECT_FALSE(arithmetic_overflow());
}
