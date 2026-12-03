#include "qft/core/config.hpp"

#include <toml++/toml.hpp>

#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <cstdint>
#include <cstdlib>
#include <limits>
#include <string>
#include <string_view>
#include <type_traits>

namespace qft::core {

namespace {

std::string key_path(std::string_view section, std::string_view key) {
  return "[" + std::string(section) + "]." + std::string(key);
}

Error type_error(std::string_view section, std::string_view key, std::string_view expected) {
  return make_error(Status::config_parse_error,
                    key_path(section, key) + " 类型应为 " + std::string(expected));
}

// 严格取值：键缺失用默认值；键存在但类型不符是错误，绝不静默回落。
template <class T>
Result<T> typed_value(const toml::table& table, std::string_view section, std::string_view key,
                      T fallback) {
  const auto node = table[key];
  if (!node) return Result<T>::ok(fallback);
  if constexpr (std::is_same_v<T, std::string>) {
    if (!node.is_string()) return Result<T>::fail(type_error(section, key, "字符串"));
    return Result<T>::ok(*node.value<T>());
  } else if constexpr (std::is_same_v<T, bool>) {
    if (!node.is_boolean()) return Result<T>::fail(type_error(section, key, "布尔值"));
    return Result<T>::ok(*node.value<T>());
  } else if constexpr (std::is_integral_v<T>) {
    if (!node.is_integer()) return Result<T>::fail(type_error(section, key, "整数"));
    // TOML integer 是 int64；直接 value<int>() 在超出 int 范围时返回 nullptr，
    // 解引用会崩溃/挂死。必须先取 int64 再显式做范围检查。
    const auto parsed = node.value<std::int64_t>();
    if (!parsed) {
      return Result<T>::fail(make_error(Status::config_parse_error,
                                        key_path(section, key) + " 整数超出支持范围"));
    }
    if (*parsed < static_cast<std::int64_t>(std::numeric_limits<T>::min()) ||
        *parsed > static_cast<std::int64_t>(std::numeric_limits<T>::max())) {
      return Result<T>::fail(
          make_error(Status::config_parse_error,
                     key_path(section, key) + " 整数超出范围 [" +
                         std::to_string(static_cast<std::int64_t>(std::numeric_limits<T>::min())) +
                         ", " +
                         std::to_string(static_cast<std::int64_t>(std::numeric_limits<T>::max())) +
                         "]"));
    }
    return Result<T>::ok(static_cast<T>(*parsed));
  } else {
    static_assert(sizeof(T) == 0, "typed_value 仅支持 string/bool/整数");
  }
}

std::string env_name(std::string_view section, std::string_view key) {
  std::string name = "QFT_";
  name.reserve(4 + section.size() + 1 + key.size());
  for (const char c : section) name.push_back(static_cast<char>(std::toupper(c)));
  name.push_back('_');
  for (const char c : key) name.push_back(static_cast<char>(std::toupper(c)));
  return name;
}

// 环境变量覆盖：字符串直接取；整数/布尔严格解析，非法值返回错误。
template <class T>
Result<void> env_override(std::string_view section, std::string_view key, T& out) {
  const std::string name = env_name(section, key);
  const char* value = std::getenv(name.c_str());
  if (!value || !*value) return Result<void>::ok();
  if constexpr (std::is_same_v<T, std::string>) {
    out = value;
  } else if constexpr (std::is_same_v<T, bool>) {
    const std::string_view text{value};
    if (text == "true" || text == "1") {
      out = true;
    } else if (text == "false" || text == "0") {
      out = false;
    } else {
      return Result<void>::fail(make_error(Status::config_parse_error,
                                           name + " 应为 true/false 或 1/0"));
    }
  } else if constexpr (std::is_integral_v<T>) {
    const std::string_view text{value};
    std::int64_t parsed{};
    const auto [end, ec] = std::from_chars(text.data(), text.data() + text.size(), parsed);
    if (ec == std::errc::result_out_of_range) {
      return Result<void>::fail(make_error(Status::config_parse_error,
                                           name + " 超出 int64 范围"));
    }
    if (ec != std::errc{} || end != text.data() + text.size()) {
      return Result<void>::fail(make_error(Status::config_parse_error, name + " 应为整数"));
    }
    if (parsed < static_cast<std::int64_t>(std::numeric_limits<T>::min()) ||
        parsed > static_cast<std::int64_t>(std::numeric_limits<T>::max())) {
      return Result<void>::fail(
          make_error(Status::config_parse_error,
                     name + " 整数超出范围 [" +
                         std::to_string(static_cast<std::int64_t>(std::numeric_limits<T>::min())) +
                         ", " +
                         std::to_string(static_cast<std::int64_t>(std::numeric_limits<T>::max())) +
                         "]"));
    }
    out = static_cast<T>(parsed);
  }
  return Result<void>::ok();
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

Result<void> validate_enums(const Config& config) {
  static constexpr std::array<std::string_view, 3> kBrokers{"paper", "ctp", "binance"};
  static constexpr std::array<std::string_view, 8> kLevels{
      "trace", "debug", "info", "warn", "warning", "error", "critical", "off"};
  if (std::find(kBrokers.begin(), kBrokers.end(), config.general.broker_mode) == kBrokers.end()) {
    return Result<void>::fail(make_error(Status::config_parse_error,
                                         "broker_mode 非法：必须是 paper / ctp / binance"));
  }
  if (std::find(kLevels.begin(), kLevels.end(), config.logging.level) == kLevels.end()) {
    return Result<void>::fail(make_error(Status::config_parse_error,
                                         "logging.level 非法：必须是 trace/debug/info/warn/"
                                         "warning/error/critical/off"));
  }
  return Result<void>::ok();
}

Result<void> validate_ranges(const Config& config) {
  if (config.ui.fps_limit < kMinFpsLimit || config.ui.fps_limit > kMaxFpsLimit) {
    return Result<void>::fail(
        make_error(Status::config_parse_error,
                   "ui.fps_limit 范围应在 " + std::to_string(kMinFpsLimit) + ".." +
                       std::to_string(kMaxFpsLimit) + " 之间"));
  }
  if (config.ui.lod_threshold < kMinLodThreshold ||
      config.ui.lod_threshold > kMaxLodThreshold) {
    return Result<void>::fail(
        make_error(Status::config_parse_error,
                   "ui.lod_threshold 范围应在 " + std::to_string(kMinLodThreshold) + ".." +
                       std::to_string(kMaxLodThreshold) + " 之间"));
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

  const toml::table empty{};
  const auto& g = general ? *general : empty;
  const auto& l = logging ? *logging : empty;
  const auto& u = ui ? *ui : empty;

  if (auto r = typed_value<std::string>(g, "general", "data_dir", config.general.data_dir); r) {
    config.general.data_dir = std::move(r.value());
  } else {
    return Result<Config>::fail(r.error());
  }
  if (auto r = typed_value<std::string>(g, "general", "broker_mode", config.general.broker_mode);
      r) {
    config.general.broker_mode = std::move(r.value());
  } else {
    return Result<Config>::fail(r.error());
  }
  if (auto r = typed_value<std::string>(l, "logging", "level", config.logging.level); r) {
    config.logging.level = std::move(r.value());
  } else {
    return Result<Config>::fail(r.error());
  }
  if (auto r = typed_value<std::string>(l, "logging", "dir", config.logging.dir); r) {
    config.logging.dir = std::move(r.value());
  } else {
    return Result<Config>::fail(r.error());
  }
  if (auto r = typed_value<bool>(l, "logging", "audit", config.logging.audit); r) {
    config.logging.audit = r.value();
  } else {
    return Result<Config>::fail(r.error());
  }
  if (auto r = typed_value<int>(u, "ui", "lod_threshold", config.ui.lod_threshold); r) {
    config.ui.lod_threshold = r.value();
  } else {
    return Result<Config>::fail(r.error());
  }
  if (auto r = typed_value<int>(u, "ui", "fps_limit", config.ui.fps_limit); r) {
    config.ui.fps_limit = r.value();
  } else {
    return Result<Config>::fail(r.error());
  }

  // 所有已知键都支持环境变量覆盖；覆盖值是字符串，按目标类型严格解析。
  const std::array<std::pair<std::string_view, std::string_view>, 7> kEnvKeys{
      {{"general", "data_dir"},    {"general", "broker_mode"}, {"logging", "level"},
       {"logging", "dir"},        {"logging", "audit"},       {"ui", "lod_threshold"},
       {"ui", "fps_limit"}}};
  for (const auto& [section, key] : kEnvKeys) {
    Result<void> applied;
    if (section == "general" && key == "data_dir") {
      applied = env_override(section, key, config.general.data_dir);
    } else if (section == "general") {
      applied = env_override(section, key, config.general.broker_mode);
    } else if (key == "level") {
      applied = env_override(section, key, config.logging.level);
    } else if (key == "dir") {
      applied = env_override(section, key, config.logging.dir);
    } else if (key == "audit") {
      applied = env_override(section, key, config.logging.audit);
    } else if (key == "lod_threshold") {
      applied = env_override(section, key, config.ui.lod_threshold);
    } else {
      applied = env_override(section, key, config.ui.fps_limit);
    }
    if (!applied) return Result<Config>::fail(applied.error());
  }

  if (const auto valid = validate_enums(config); !valid) {
    return Result<Config>::fail(valid.error());
  }
  if (const auto valid = validate_ranges(config); !valid) {
    return Result<Config>::fail(valid.error());
  }
  return config;
}

std::string default_config_toml() {
  return R"(# qfterm 默认配置；所有键均可省略，缺省值即可运行。
# 任意键都可用环境变量覆盖：QFT_<SECTION>_<KEY>（大写）。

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
