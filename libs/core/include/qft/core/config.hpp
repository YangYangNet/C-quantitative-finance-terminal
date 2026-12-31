#pragma once

#include <string>
#include <vector>

#include "qft/core/result.hpp"

namespace qft::core {

// S0 最小配置：随实现推进再按真实模块增加键，不预先编造契约。
struct Config {
  std::string data_root{"data"};
  std::string log_dir{"logs"};
  std::string log_level{"info"};
};

// 分层加载：默认 → config.toml → 用户覆盖文件 → 环境变量（QFT_*）。
// 启动时全量校验；解析或校验失败返回文件名与行号。
[[nodiscard]] Result<Config> load_config(const std::vector<std::string>& files = {"config/config.toml"});

}  // namespace qft::core
