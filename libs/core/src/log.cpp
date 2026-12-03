#include "qft/core/log.hpp"

#include <spdlog/async.h>
#include <spdlog/sinks/daily_file_sink.h>
#include <spdlog/spdlog.h>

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

void write(spdlog::level::level_enum level, std::string_view message) noexcept {
  if (!g_logger) return;
  // fmt 格式串固定为 "{}"，消息作为参数传入；内容里的 `{}` 不会被当成占位符。
  g_logger->log(level, "{}", message);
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

void log_info(std::string_view message) noexcept { write(spdlog::level::info, message); }
void log_warn(std::string_view message) noexcept { write(spdlog::level::warn, message); }
void log_error(std::string_view message) noexcept { write(spdlog::level::err, message); }

void shutdown_log() noexcept {
  if (!g_logger) return;
  try {
    // 先投递 flush 消息，再让线程池析构——~thread_pool() 会发 terminate 并 join
    // 所有工作线程，队列里的日志与 flush 都会先被处理完，不会丢日志。
    g_logger->flush();
    spdlog::drop(g_logger->name());  // 移除 registry 与 default logger 的引用
    spdlog::shutdown();              // 释放线程池（阻塞直到 join 完成）
    for (const auto& sink : g_logger->sinks()) {
      sink->flush();  // 确保文件缓冲落盘
    }
  } catch (...) {
  }
  g_logger.reset();  // 最后一个 shared_ptr：关闭文件句柄
}

}  // namespace qft::core
