#include <gtest/gtest.h>

#include <qft/core/config.hpp>

#include <filesystem>
#include <fstream>
#include <string>

namespace {

std::filesystem::path write_temp(const std::string& name, const std::string& content) {
  const auto path = std::filesystem::temp_directory_path() / name;
  std::ofstream out(path, std::ios::binary | std::ios::trunc);
  out << content;
  return path;
}

}  // namespace

TEST(Config, DefaultsWhenMissing) {
  const auto path = write_temp("qft_config_defaults.toml", "");
  const auto config = qft::core::load_config(path);
  ASSERT_TRUE(config);
  EXPECT_EQ(config->general.broker_mode, "paper");
  EXPECT_EQ(config->ui.fps_limit, 60);
  EXPECT_TRUE(config->logging.audit);
  std::filesystem::remove(path);
}

TEST(Config, ReadsValues) {
  const auto path = write_temp("qft_config_values.toml", R"(
[general]
data_dir = "D:/data"
broker_mode = "ctp"
[logging]
level = "debug"
[ui]
fps_limit = 30
)");
  const auto config = qft::core::load_config(path);
  ASSERT_TRUE(config);
  EXPECT_EQ(config->general.data_dir, "D:/data");
  EXPECT_EQ(config->general.broker_mode, "ctp");
  EXPECT_EQ(config->logging.level, "debug");
  EXPECT_EQ(config->ui.fps_limit, 30);
  EXPECT_EQ(config->ui.lod_threshold, 2000);
  std::filesystem::remove(path);
}

TEST(Config, InvalidTomlReportsLine) {
  const auto path = write_temp("qft_config_bad.toml", "[general\nlevel = 1\n");
  const auto config = qft::core::load_config(path);
  ASSERT_FALSE(config);
  EXPECT_EQ(config.error().code, qft::core::Status::config_parse_error);
  EXPECT_NE(config.error().message.find("行"), std::string::npos);
  std::filesystem::remove(path);
}

TEST(Config, UnknownKeyIsRejected) {
  const auto path = write_temp("qft_config_unknown.toml", "[general]\nbroker_mod = \"ctp\"\n");
  const auto config = qft::core::load_config(path);
  ASSERT_FALSE(config);
  EXPECT_NE(config.error().message.find("broker_mod"), std::string::npos);
  std::filesystem::remove(path);
}

TEST(Config, MissingFileIsAnError) {
  const auto config = qft::core::load_config("D:/definitely-not-here-qft/config.toml");
  EXPECT_FALSE(config);
}
