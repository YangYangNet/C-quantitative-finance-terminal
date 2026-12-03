#include <gtest/gtest.h>

#include <qft/core/version.hpp>

TEST(M0Smoke, ToolchainIsAlive)
{
    EXPECT_EQ(2 + 2, 4);
}

TEST(M0Smoke, VersionIsEmbedded)
{
    EXPECT_FALSE(qft::core::kVersion.empty());
    EXPECT_EQ(qft::core::kVersion.substr(0, 5), "0.1.0");
    EXPECT_EQ(qft::core::kBuildLabel, "m0");
}
