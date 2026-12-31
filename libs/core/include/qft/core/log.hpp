#pragma once

#include <string_view>

#include "qft/core/result.hpp"

namespace qft::core {

// 日志目录固定由配置 logging.dir 指定（默认 logs/），按天滚动，禁止落在仓库根目录。
// 决策时间来自 LogicClock；日志时间戳仅用于人工观测，不作为决策输入。
[[nodiscard]] VoidResult init_log(std::string_view dir, std::string_view level);

void flush_log();

void log_info(std::string_view msg, std::string_view run_id = {},
              std::string_view decision_id = {});
void log_warn(std::string_view msg, std::string_view run_id = {},
              std::string_view decision_id = {});
void log_error(std::string_view msg, std::string_view run_id = {},
               std::string_view decision_id = {});

}  // namespace qft::core
