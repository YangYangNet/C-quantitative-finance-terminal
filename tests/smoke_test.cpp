#include <gtest/gtest.h>

#include <string_view>

#ifndef QFT_VERSION
#define QFT_VERSION "0.1.0-m0"
#endif

TEST(M0Smoke, ToolchainIsAlive)
{
    EXPECT_EQ(2 + 2, 4);
}

TEST(M0Smoke, VersionIsEmbedded)
{
    constexpr std::string_view version{QFT_VERSION};
    EXPECT_FALSE(version.empty());
    EXPECT_EQ(version.substr(0, 5), "0.1.0");
}
