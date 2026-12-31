#include <gtest/gtest.h>

#include <map>
#include <string>

#include "qft/strategy/params.hpp"
#include "qft/strategy/strategy.hpp"

using namespace qft;

TEST(ParamSchema, FillsDefaultsAndCoercesValues) {
  strategy::ParamSchema schema;
  schema.add(strategy::ParamSpec{"fast", strategy::ParamType::integer, "5", true, 2.0, 60.0, ""});
  schema.add(strategy::ParamSpec{"rate", strategy::ParamType::decimal, "0.0015", true, 0.0, 1.0,
                                 ""});
  schema.add(strategy::ParamSpec{"allow_short", strategy::ParamType::boolean, "false", false, 0.0,
                                 0.0, ""});

  const auto defaults = schema.validate({});
  ASSERT_TRUE(defaults.has_value()) << defaults.error().message;
  EXPECT_EQ(defaults->integer("fast"), 5);
  EXPECT_EQ(defaults->decimal("rate").raw(), 150000);
  EXPECT_FALSE(defaults->boolean("allow_short"));

  const auto custom = schema.validate({{"fast", "12"}, {"rate", "0.002"}, {"allow_short", "true"}});
  ASSERT_TRUE(custom.has_value()) << custom.error().message;
  EXPECT_EQ(custom->integer("fast"), 12);
  EXPECT_EQ(custom->decimal("rate").raw(), 200000);
  EXPECT_TRUE(custom->boolean("allow_short"));
}

TEST(ParamSchema, RejectsUnknownOutOfRangeAndMalformed) {
  strategy::ParamSchema schema;
  schema.add(strategy::ParamSpec{"fast", strategy::ParamType::integer, "5", true, 2.0, 60.0, ""});

  auto unknown = schema.validate({{"nope", "1"}});
  EXPECT_FALSE(unknown.has_value());
  EXPECT_EQ(unknown.error().code, core::Status::invalid_argument);

  auto out_of_range = schema.validate({{"fast", "1"}});
  EXPECT_FALSE(out_of_range.has_value());

  auto malformed = schema.validate({{"fast", "5x"}});
  EXPECT_FALSE(malformed.has_value());
}

TEST(StrategyRegistry, CreatesBuiltinMaCross) {
  strategy::register_builtin_strategies();
  auto s = strategy::StrategyRegistry::instance().create("ma_cross");
  ASSERT_NE(s, nullptr);
  EXPECT_EQ(s->name(), "ma_cross");
  EXPECT_EQ(s->version().rfind("ma-cross@1+", 0), 0u);
  EXPECT_EQ(s->version().size(), std::string_view("ma-cross@1+").size() + 8u);
  EXPECT_EQ(s->schema().specs().size(), 3u);
  EXPECT_EQ(strategy::StrategyRegistry::instance().create("missing"), nullptr);
}
