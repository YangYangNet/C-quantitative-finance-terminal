#include "qft/core/log.hpp"

#include <spdlog/async.h>
#include <spdlog/sinks/daily_file_sink.h>
#include <spdlog/spdlog.h>

#include <array>
#include <filesystem>
#include <string>

namespace qft::core {

namespace {
std::shared_ptr<spdlog::logger> g_logger;

spdlog::level::level_enum parse_level(std::string_view level) noexcept {
  if (level == "trace") return spdlog::level::trace;
  if (level == "debug") return spdlog::level::debug;
  if (level == "warn" || level == "warning") return spdlog::level::warn;
  if (level == "error") return spdlog::level::err;
  if (level == "critical") return spdlog::level::critical;
  if (level == "off") return spdlog::level::off;
  return spdlog::level::info;
}
}  // namespace

bool init_log(std::string_view dir, std::string_view level) {
  shutdown_log();
  try {
    const std::filesystem::path root{std::string{dir}};
    std::filesystem::create_directories(root);
    auto sink = std::make_shared<spdlog::sinks::daily_file_sink_mt>(
        (root / "qfterm.log").string(), 0, 0, false);
    if (!spdlog::thread_pool()) {
      spdlog::init_thread_pool(8192, 1);
    }
    g_logger = std::make_shared<spdlog::async_logger>(
        "qft", std::move(sink), spdlog::thread_pool(), spdlog::async_overflow_policy::block);
    g_logger->set_level(parse_level(level));
    g_logger->set_pattern("[%Y-%m-%d %H:%M:%S.%e] [%l] %v");
    spdlog::set_default_logger(g_logger);
    return true;
  } catch (const std::exception&) {
    return false;
  }
}

std::shared_ptr<spdlog::logger> logger() {
  if (!g_logger) return spdlog::default_logger();
  return g_logger;
}

void shutdown_log() noexcept {
  if (g_logger) {
    spdlog::drop(g_logger->name());
    g_logger.reset();
  }
}

}  // namespace qft::core
