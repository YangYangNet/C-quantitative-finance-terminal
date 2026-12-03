#include <gtest/gtest.h>

#include <qft/core/config.hpp>

#include <cstdlib>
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

void set_env(const char* name, const std::string& value) {
#ifdef _WIN32
  _putenv_s(name, value.c_str());
#else
  setenv(name, value.c_str(), 1);
#endif
}

void unset_env(const char* name) {
#ifdef _WIN32
  _putenv_s(name, "");
#else
  unsetenv(name);
#endif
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
  // 用临时目录下的随机名，不硬编码其他盘符的路径。
  const auto missing = std::filesystem::temp_directory_path() /
                       "qft-definitely-missing-dir" / "config.toml";
  std::filesystem::remove_all(missing.parent_path());
  EXPECT_FALSE(qft::core::load_config(missing));
}

TEST(Config, WrongTypeIsAnError) {
  // fps_limit 写成字符串，不得静默回落到整数默认值。
  const auto path = write_temp("qft_config_type.toml", "[ui]\nfps_limit = \"60\"\n");
  const auto config = qft::core::load_config(path);
  ASSERT_FALSE(config);
  EXPECT_NE(config.error().message.find("fps_limit"), std::string::npos);
  EXPECT_NE(config.error().message.find("整数"), std::string::npos);
  std::filesystem::remove(path);
}

TEST(Config, EnumValuesAreValidated) {
  auto bad_broker = write_temp("qft_config_bad_broker.toml", "[general]\nbroker_mode = \"foo\"\n");
  EXPECT_FALSE(qft::core::load_config(bad_broker));
  std::filesystem::remove(bad_broker);

  auto bad_level = write_temp("qft_config_bad_level.toml", "[logging]\nlevel = \"nonsense\"\n");
  EXPECT_FALSE(qft::core::load_config(bad_level));
  std::filesystem::remove(bad_level);
}

TEST(Config, EnvironmentOverridesAllKnownKeys) {
  const auto path = write_temp("qft_config_env.toml", R"(
[general]
data_dir = "original"
broker_mode = "paper"
[logging]
level = "info"
dir = "origlogs"
audit = false
[ui]
lod_threshold = 10
fps_limit = 30
)");
  set_env("QFT_GENERAL_DATA_DIR", "from-env");
  set_env("QFT_GENERAL_BROKER_MODE", "binance");
  set_env("QFT_LOGGING_LEVEL", "warn");
  set_env("QFT_LOGGING_DIR", "envlogs");
  set_env("QFT_LOGGING_AUDIT", "true");
  set_env("QFT_UI_LOD_THRESHOLD", "99");
  set_env("QFT_UI_FPS_LIMIT", "120");

  const auto config = qft::core::load_config(path);
  ASSERT_TRUE(config);
  EXPECT_EQ(config->general.data_dir, "from-env");
  EXPECT_EQ(config->general.broker_mode, "binance");
  EXPECT_EQ(config->logging.level, "warn");
  EXPECT_EQ(config->logging.dir, "envlogs");
  EXPECT_TRUE(config->logging.audit);
  EXPECT_EQ(config->ui.lod_threshold, 99);
  EXPECT_EQ(config->ui.fps_limit, 120);

  for (const char* name : {"QFT_GENERAL_DATA_DIR", "QFT_GENERAL_BROKER_MODE", "QFT_LOGGING_LEVEL",
                           "QFT_LOGGING_DIR", "QFT_LOGGING_AUDIT", "QFT_UI_LOD_THRESHOLD",
                           "QFT_UI_FPS_LIMIT"}) {
    unset_env(name);
  }
  std::filesystem::remove(path);
}

TEST(Config, InvalidEnvironmentValueIsAnError) {
  const auto path = write_temp("qft_config_bad_env.toml", "");
  set_env("QFT_UI_FPS_LIMIT", "not-a-number");
  const auto config = qft::core::load_config(path);
  ASSERT_FALSE(config);
  EXPECT_NE(config.error().message.find("QFT_UI_FPS_LIMIT"), std::string::npos);
  unset_env("QFT_UI_FPS_LIMIT");
  std::filesystem::remove(path);
}

TEST(Config, IntegerOverflowInTomlIsRejected) {
  // 回归：2147483648 曾让 node.value<int>() 返回 nullptr，解引用后卡死/崩溃。
  const auto path = write_temp("qft_config_overflow.toml", "[ui]\nfps_limit = 2147483648\n");
  const auto config = qft::core::load_config(path);
  ASSERT_FALSE(config);
  EXPECT_EQ(config.error().code, qft::core::Status::config_parse_error);
  EXPECT_NE(config.error().message.find("fps_limit"), std::string::npos);
  EXPECT_NE(config.error().message.find("范围"), std::string::npos);
  std::filesystem::remove(path);
}

TEST(Config, IntegerOverflowInEnvironmentIsRejected) {
  const auto path = write_temp("qft_config_env_overflow.toml", "");
  set_env("QFT_UI_FPS_LIMIT", "2147483648");
  const auto config = qft::core::load_config(path);
  ASSERT_FALSE(config);
  EXPECT_EQ(config.error().code, qft::core::Status::config_parse_error);
  EXPECT_NE(config.error().message.find("QFT_UI_FPS_LIMIT"), std::string::npos);
  EXPECT_NE(config.error().message.find("范围"), std::string::npos);
  unset_env("QFT_UI_FPS_LIMIT");
  std::filesystem::remove(path);
}

TEST(Config, NumericRangesAreValidated) {
  struct Case {
    const char* name;
    std::string toml;
    const char* keyword;
  };
  const Case cases[] = {
      {"fps_zero", "[ui]\nfps_limit = 0\n", "fps_limit"},
      {"fps_too_high", "[ui]\nfps_limit = 241\n", "fps_limit"},
      {"lod_zero", "[ui]\nlod_threshold = 0\n", "lod_threshold"},
      {"lod_too_high", "[ui]\nlod_threshold = 100001\n", "lod_threshold"},
  };
  for (const auto& item : cases) {
    const auto path = write_temp(std::string{"qft_config_range_"} + item.name + ".toml",
                                 item.toml);
    const auto config = qft::core::load_config(path);
    ASSERT_FALSE(config) << item.name;
    EXPECT_EQ(config.error().code, qft::core::Status::config_parse_error) << item.name;
    EXPECT_NE(config.error().message.find(item.keyword), std::string::npos) << item.name;
    EXPECT_NE(config.error().message.find("范围"), std::string::npos) << item.name;
    EXPECT_NE(config.error().message.find("之间"), std::string::npos) << item.name;
    std::filesystem::remove(path);
  }
}

TEST(Config, BoundaryValuesAreAccepted) {
  const auto path = write_temp("qft_config_boundary.toml",
                               "[ui]\nfps_limit = 240\nlod_threshold = 100000\n");
  const auto config = qft::core::load_config(path);
  ASSERT_TRUE(config);
  EXPECT_EQ(config->ui.fps_limit, qft::core::kMaxFpsLimit);
  EXPECT_EQ(config->ui.lod_threshold, qft::core::kMaxLodThreshold);
  std::filesystem::remove(path);
}
