#pragma once

#include <memory>
#include <string_view>

namespace spdlog {
class logger;
}

namespace qft::core {

// 异步日志：按天切文件，线程池溢出时阻塞而不是丢日志。
// 重复调用会先关闭旧 logger。
bool init_log(std::string_view dir, std::string_view level = "info");
[[nodiscard]] std::shared_ptr<spdlog::logger> logger();
void shutdown_log() noexcept;

}  // namespace qft::core
