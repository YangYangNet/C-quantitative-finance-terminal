#include <gtest/gtest.h>

#include <qft/indicators/moving_average.hpp>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

namespace {

TEST(Indicators, SmaHasExplicitWarmupPeriod) {
  const std::vector<std::int64_t> values{1, 2, 3, 4, 5};
  const auto result = qft::indicators::sma(values, 3);
  ASSERT_EQ(result.size(), values.size());
  EXPECT_FALSE(result[0].has_value());
  EXPECT_FALSE(result[1].has_value());
  ASSERT_TRUE(result[2].has_value());
  EXPECT_DOUBLE_EQ(*result[2], 2.0);
  EXPECT_DOUBLE_EQ(*result[3], 3.0);
  EXPECT_DOUBLE_EQ(*result[4], 4.0);
}

TEST(Indicators, SmaOfSingleBarIsTheBarItself) {
  const std::vector<std::int64_t> values{7, 9};
  const auto result = qft::indicators::sma(values, 1);
  ASSERT_EQ(result.size(), 2u);
  EXPECT_DOUBLE_EQ(*result[0], 7.0);
  EXPECT_DOUBLE_EQ(*result[1], 9.0);
}

TEST(Indicators, InvalidPeriodKeepsLengthAndEmitsNoValues) {
  const std::vector<std::int64_t> values{1, 2, 3};
  for (const std::size_t period : {std::size_t{0}, std::size_t{4}}) {
    const auto result = qft::indicators::sma(values, period);
    ASSERT_EQ(result.size(), values.size());
    for (const auto& value : result) EXPECT_FALSE(value.has_value());
    const auto ema_result = qft::indicators::ema(values, period);
    ASSERT_EQ(ema_result.size(), values.size());
    for (const auto& value : ema_result) EXPECT_FALSE(value.has_value());
  }
}

TEST(Indicators, EmaSeedIsSmaAndThenUsesAlphaRecursion) {
  const std::vector<std::int64_t> values{10, 20, 30, 40};
  const auto result = qft::indicators::ema(values, 3);
  ASSERT_EQ(result.size(), values.size());
  EXPECT_FALSE(result[0].has_value());
  EXPECT_FALSE(result[1].has_value());
  ASSERT_TRUE(result[2].has_value());
  EXPECT_DOUBLE_EQ(*result[2], 20.0);  // SMA(10,20,30) 播种
  const double alpha = 2.0 / 4.0;
  EXPECT_DOUBLE_EQ(*result[3], alpha * 40.0 + (1.0 - alpha) * 20.0);
}

}  // namespace
