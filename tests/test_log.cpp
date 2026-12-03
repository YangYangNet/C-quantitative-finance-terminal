#include <gtest/gtest.h>

#include <qft/core/log.hpp>

#include <spdlog/spdlog.h>

#include <filesystem>

TEST(Log, InitAndShutdown) {
  const auto dir = std::filesystem::temp_directory_path() / "qft_log_test";
  std::filesystem::create_directories(dir);
  EXPECT_TRUE(qft::core::init_log(dir.string(), "debug"));
  auto active = qft::core::logger();
  ASSERT_NE(active, nullptr);
  active->info("M0 log smoke test");
  qft::core::shutdown_log();
  // 异步 logger 的线程池仍在刷盘，删除失败不应让测试报错。
  std::error_code ec;
  std::filesystem::remove_all(dir, ec);
}
