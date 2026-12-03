#include <gtest/gtest.h>

#include <qft/core/money.hpp>

using namespace qft::core;

TEST(Money, PriceTimesQty) {
  const Money value = price_from_raw(3245'5000'0000LL) * Qty{3};
  EXPECT_EQ(value.v.raw(), 9736'5000'0000LL);
  EXPECT_EQ(to_string(value, 2), "9736.50");
}

TEST(Money, StrongTypesDoNotMix) {
  EXPECT_EQ(price_from_raw(100) + price_from_raw(50), price_from_raw(150));
  EXPECT_EQ(Qty{7} - Qty{2}, Qty{5});
}

TEST(Money, FeeUsesRatio) {
  const Money fee = money_from_raw(100'0000'0000LL) * 0.001;
  EXPECT_EQ(to_string(fee, 4), "0.1000");
}

TEST(Money, SaturationOnOverflow) {
  const Money huge = price_from_raw(9'0000'0000'0000'0000LL) * Qty{1000};
  EXPECT_EQ(huge.v.raw(), std::numeric_limits<std::int64_t>::max());
}
