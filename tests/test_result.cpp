#include <gtest/gtest.h>

#include <qft/core/result.hpp>

using qft::core::Error;
using qft::core::Result;
using qft::core::Status;

TEST(Result, HoldsValue) {
  Result<int> value = Result<int>::ok(42);
  ASSERT_TRUE(value);
  EXPECT_EQ(value.value(), 42);
  EXPECT_EQ(*value, 42);
}

TEST(Result, HoldsError) {
  auto value = Result<int>::fail(Error{Status::config_parse_error, "bad"});
  ASSERT_FALSE(value);
  EXPECT_EQ(value.error().code, Status::config_parse_error);
  EXPECT_EQ(value.error().message, "bad");
}

TEST(Result, VoidSpecialization) {
  auto ok = Result<void>::ok();
  EXPECT_TRUE(ok);
  auto bad = Result<void>::fail(Error{Status::internal_error, "oops"});
  EXPECT_FALSE(bad);
  EXPECT_EQ(bad.error().message, "oops");
}
