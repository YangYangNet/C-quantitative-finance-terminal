#include "qft/core/config.hpp"

#include <cstdlib>
#include <string_view>

#include <toml++/toml.hpp>

namespace qft::core {

namespace {

std::string env_or(std::string_view name, std::string fallback) {
  const char* v = std::getenv(std::string(name).c_str());
  return (v != nullptr && *v != '\0') ? std::string(v) : std::move(fallback);
}

bool is_valid_level(std::string_view level) noexcept {
  return level == "trace" || level == "debug" || level == "info" ||
         level == "warn" || level == "error" || level == "critical";
}

}  // namespace

Result<Config> load_config(const std::vector<std::string>& files) {
  Config cfg;
  std::string last_file;

  for (const auto& file : files) {
    last_file = file;
    try {
      const toml::table tbl = toml::parse_file(file);
      if (const auto v = tbl["data"]["root"].value<std::string_view>()) {
        cfg.data_root = std::string(*v);
      }
      if (const auto v = tbl["logging"]["dir"].value<std::string_view>()) {
        cfg.log_dir = std::string(*v);
      }
      if (const auto v = tbl["logging"]["level"].value<std::string_view>()) {
        cfg.log_level = std::string(*v);
      }
    } catch (const toml::parse_error& e) {
      return Result<Config>::fail(make_error(
          Status::config_error, std::string(e.description()), file,
          static_cast<int>(e.source().begin.line)));
    } catch (const std::exception& e) {
      return Result<Config>::fail(make_error(Status::config_error, e.what(), file, 0));
    }
  }

  cfg.data_root = env_or("QFT_DATA_ROOT", cfg.data_root);
  cfg.log_dir = env_or("QFT_LOG_DIR", cfg.log_dir);
  cfg.log_level = env_or("QFT_LOG_LEVEL", cfg.log_level);

  if (cfg.data_root.empty()) {
    return Result<Config>::fail(
        make_error(Status::config_error, "data.root 不得为空", last_file, 0));
  }
  if (cfg.log_dir.empty()) {
    return Result<Config>::fail(
        make_error(Status::config_error, "logging.dir 不得为空", last_file, 0));
  }
  if (!is_valid_level(cfg.log_level)) {
    return Result<Config>::fail(make_error(
        Status::config_error, "logging.level 非法: " + cfg.log_level, last_file, 0));
  }
  return Result<Config>::ok(std::move(cfg));
}

}  // namespace qft::core
