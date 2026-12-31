#include <gtest/gtest.h>

#include <atomic>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>

#include "qft/core/config.hpp"
#include "qft/core/log.hpp"

using namespace qft::core;

namespace {

struct TempFile {
  explicit TempFile(const std::string& content) {
    static std::atomic<int> counter{0};
    const auto dir = std::filesystem::current_path() / "build" / "unit_tmp";
    std::filesystem::create_directories(dir);
    path = dir / ("qft_cfg_test_" + std::to_string(++counter) + ".toml");
    std::ofstream out(path);
    out << content;
  }
  ~TempFile() { std::error_code ec; std::filesystem::remove(path, ec); }
  std::filesystem::path path;
};

}  // namespace

TEST(Config, LoadsDefaultsAndOverrides) {
  TempFile f("[data]\nroot = \"lake\"\n[logging]\ndir = \"my_logs\"\nlevel = \"debug\"\n");
  const auto cfg = load_config({f.path.string()});
  ASSERT_TRUE(cfg.has_value()) << cfg.error().message << " line=" << cfg.error().line;
  EXPECT_EQ(cfg->data_root, "lake");
  EXPECT_EQ(cfg->log_dir, "my_logs");
  EXPECT_EQ(cfg->log_level, "debug");
}

TEST(Config, ParseErrorReportsLine) {
  TempFile f("[data]\nroot = \"lake\"\n[logging\nlevel = \"info\"\n");
  const auto cfg = load_config({f.path.string()});
  ASSERT_FALSE(cfg.has_value());
  EXPECT_EQ(cfg.error().code, Status::config_error);
  EXPECT_GT(cfg.error().line, 0);
}

TEST(Config, RejectsInvalidLevel) {
  TempFile f("[logging]\nlevel = \"verbose\"\n");
  const auto cfg = load_config({f.path.string()});
  ASSERT_FALSE(cfg.has_value());
  EXPECT_EQ(cfg.error().code, Status::config_error);
}

TEST(Log, WritesIntoConfiguredDir) {
  static std::atomic<int> counter{0};
  const auto dir = std::filesystem::current_path() / "build" / "unit_tmp" /
                   ("qft_log_test_" + std::to_string(++counter));
  const auto res = init_log(dir.string(), "info");
  ASSERT_TRUE(res.has_value()) << res.error().message;
  log_info("hello", "run-1", "dec-9");
  flush_log();

  bool found = false;
  for (const auto& entry : std::filesystem::directory_iterator(dir)) {
    std::ifstream in(entry.path());
    std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    if (text.find("[run=run-1] [decision=dec-9] hello") != std::string::npos) {
      found = true;
    }
  }
  EXPECT_TRUE(found);
}
