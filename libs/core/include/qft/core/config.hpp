#pragma once

#include <filesystem>
#include <string>

#include "qft/core/result.hpp"

namespace qft::core {

inline constexpr int kMinFpsLimit = 1;
inline constexpr int kMaxFpsLimit = 240;
inline constexpr int kMinLodThreshold = 1;
inline constexpr int kMaxLodThreshold = 100000;

struct Config {
  struct General {
    std::string data_dir = "D:/qfterm-data";
    std::string broker_mode = "paper";  // paper | ctp | binance
  } general;

  struct Logging {
    std::string level = "info";
    std::string dir = "logs";
    bool audit = true;
  } logging;

  struct Ui {
    int lod_threshold = 2000;
    int fps_limit = 60;
  } ui;
};

// 缺省即可运行；未知键、类型不符、整数越界、枚举非法、数值超出范围均报错。
// 所有已知键都支持 QFT_<SECTION>_<KEY> 环境变量覆盖（全大写），按目标类型严格解析。
Result<Config> load_config(const std::filesystem::path& path);

// 生成一份带注释的默认配置，供 qft-cli config init 使用。
std::string default_config_toml();

}  // namespace qft::core
