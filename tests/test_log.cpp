#include <gtest/gtest.h>

#include <qft/core/log.hpp>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <thread>

namespace {

// 异步日志按天切文件：qfterm.YYYY-MM-DD.log。找到唯一匹配的日志文件。
std::filesystem::path find_log(const std::filesystem::path& dir) {
  for (const auto& entry : std::filesystem::directory_iterator(dir)) {
    if (entry.is_regular_file() && entry.path().string().find("qfterm") != std::string::npos) {
      return entry.path();
    }
  }
  return {};
}

}  // namespace

TEST(Log, InitWriteShutdownFlushesToDisk) {
  const auto dir = std::filesystem::temp_directory_path() / "qft_log_test";
  std::filesystem::remove_all(dir);
  ASSERT_TRUE(qft::core::init_log(dir.string(), "debug"));

  constexpr std::string_view kMarker = "M0 log content assertion marker";
  qft::core::log_info(kMarker);
  qft::core::log_warn("warning with {} braces must be literal");
  qft::core::shutdown_log();  // 必须等队列落盘

  const auto log_file = find_log(dir);
  ASSERT_FALSE(log_file.empty()) << "日志文件不存在";
  std::string text;
  {
    std::ifstream in(log_file, std::ios::binary);
    ASSERT_TRUE(in.is_open());
    std::ostringstream contents;
    contents << in.rdbuf();
    text = contents.str();
  }  // 必须在这里关闭读句柄，否则 Windows 上 remove_all 会被占用。
  EXPECT_NE(text.find(kMarker), std::string::npos) << "日志内容未落盘：\n" << text;
  EXPECT_NE(text.find("warning with {} braces must be literal"), std::string::npos);

  // Windows 上文件句柄释放可能有极短延迟；重试而非用 error_code 静默吞掉失败。
  bool removed = false;
  for (int attempt = 0; attempt < 20 && !removed; ++attempt) {
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    removed = !std::filesystem::exists(dir);
    if (!removed) std::this_thread::sleep_for(std::chrono::milliseconds{50});
  }
  EXPECT_TRUE(removed) << "临时日志目录无法清理：" << dir.string();
}
