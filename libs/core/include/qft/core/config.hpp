#pragma once

#include <filesystem>
#include <string>

#include "qft/core/result.hpp"

namespace qft::core {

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

// 缺省即可运行；未知键报错；环境变量 QFT_<SECTION>_<KEY> 覆盖文件值。
Result<Config> load_config(const std::filesystem::path& path);

// 生成一份带注释的默认配置，供 qft-cli config init 使用。
std::string default_config_toml();

}  // namespace qft::core
