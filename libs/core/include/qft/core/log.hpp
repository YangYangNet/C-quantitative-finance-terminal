#pragma once

#include <string_view>

namespace qft::core {

// 异步日志：按天切文件，线程池溢出时阻塞而不是丢日志。
// 重复调用会先关闭旧 logger（并等待队列排空）。
// 公共接口不暴露 spdlog 类型，第三方头文件不会传播给上层。
bool init_log(std::string_view dir, std::string_view level = "info");
void log_info(std::string_view message) noexcept;
void log_warn(std::string_view message) noexcept;
void log_error(std::string_view message) noexcept;
// 刷新异步队列、落盘后再销毁 logger；调用后本进程可再次 init_log。
void shutdown_log() noexcept;

}  // namespace qft::core
