#include "qft/core/config.hpp"

#include <toml++/toml.hpp>

#include <array>
#include <cstdlib>
#include <string>
#include <string_view>

namespace qft::core {

namespace {

template <class T>
T value_or(const toml::table& table, std::string_view key, T fallback) {
  const auto node = table[key];
  return node ? node.value_or(fallback) : fallback;
}

std::string env_override(std::string_view section, std::string_view key) {
  const std::string name = "QFT_" + std::string(section) + "_" + std::string(key);
  const char* value = std::getenv(name.c_str());
  return value ? std::string{value} : std::string{};
}

Result<void> reject_unknown_keys(const toml::table& root) {
  static constexpr std::array<std::string_view, 3> kSections{"general", "logging", "ui"};
  for (const auto& [section, node] : root) {
    bool known_section = false;
    for (const auto candidate : kSections) {
      if (section == candidate) {
        known_section = true;
        break;
      }
    }
    if (!known_section) {
      return Result<void>::fail(
          make_error(Status::config_parse_error, "未知配置段 [" + std::string(section) + "]"));
    }
    const auto* table = node.as_table();
    if (!table) {
      return Result<void>::fail(make_error(Status::config_parse_error,
                                           "配置段 [" + std::string(section) + "] 不是表"));
    }
    for (const auto& [key, ignored] : *table) {
      (void)ignored;
      bool known_key = false;
      if (section == "general") {
        known_key = key == "data_dir" || key == "broker_mode";
      } else if (section == "logging") {
        known_key = key == "level" || key == "dir" || key == "audit";
      } else if (section == "ui") {
        known_key = key == "lod_threshold" || key == "fps_limit";
      }
      if (!known_key) {
        return Result<void>::fail(make_error(
            Status::config_parse_error,
            "未知配置项 [" + std::string(section) + "]." + std::string(key)));
      }
    }
  }
  return Result<void>::ok();
}

}  // namespace

Result<Config> load_config(const std::filesystem::path& path) {
  toml::table root;
  try {
    root = toml::parse_file(path.string());
  } catch (const toml::parse_error& error) {
    const auto source = error.source();
    const std::string message = "TOML 解析失败，行 " + std::to_string(source.begin.line) +
                                "，列 " + std::to_string(source.begin.column) + "：" +
                                error.what();
    return Result<Config>::fail(make_error(Status::config_parse_error, message));
  } catch (const std::exception& error) {
    return Result<Config>::fail(
        make_error(Status::config_parse_error, std::string{"读取配置失败："} + error.what()));
  }

  const auto unknown = reject_unknown_keys(root);
  if (!unknown) return Result<Config>::fail(unknown.error());

  Config config;
  const auto& general = root["general"].as_table();
  const auto& logging = root["logging"].as_table();
  const auto& ui = root["ui"].as_table();

  if (general) {
    config.general.data_dir = value_or<std::string>(*general, "data_dir", config.general.data_dir);
    config.general.broker_mode =
        value_or<std::string>(*general, "broker_mode", config.general.broker_mode);
  }
  if (logging) {
    config.logging.level = value_or<std::string>(*logging, "level", config.logging.level);
    config.logging.dir = value_or<std::string>(*logging, "dir", config.logging.dir);
    config.logging.audit = value_or<bool>(*logging, "audit", config.logging.audit);
  }
  if (ui) {
    config.ui.lod_threshold = value_or<int>(*ui, "lod_threshold", config.ui.lod_threshold);
    config.ui.fps_limit = value_or<int>(*ui, "fps_limit", config.ui.fps_limit);
  }

  if (const auto value = env_override("GENERAL", "DATA_DIR"); !value.empty()) {
    config.general.data_dir = value;
  }
  if (const auto value = env_override("GENERAL", "BROKER_MODE"); !value.empty()) {
    config.general.broker_mode = value;
  }
  if (const auto value = env_override("LOGGING", "LEVEL"); !value.empty()) {
    config.logging.level = value;
  }
  if (const auto value = env_override("UI", "FPS_LIMIT"); !value.empty()) {
    try {
      config.ui.fps_limit = std::stoi(value);
    } catch (const std::exception&) {
      return Result<Config>::fail(
          make_error(Status::config_parse_error, "QFT_UI_FPS_LIMIT 不是整数"));
    }
  }
  return config;
}

std::string default_config_toml() {
  return R"(# qfterm 默认配置；所有键均可省略，缺省值即可运行。

[general]
data_dir = "D:/qfterm-data"
broker_mode = "paper"

[logging]
level = "info"
dir = "logs"
audit = true

[ui]
lod_threshold = 2000
fps_limit = 60
)";
}

}  // namespace qft::core
