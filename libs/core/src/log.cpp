#include "qft/core/log.hpp"

#include <filesystem>
#include <string>

#include <spdlog/sinks/daily_file_sink.h>
#include <spdlog/spdlog.h>

namespace qft::core {

namespace {

std::string with_ids(std::string_view msg, std::string_view run_id,
                     std::string_view decision_id) {
  std::string out;
  out.reserve(msg.size() + run_id.size() + decision_id.size() + 16);
  if (!run_id.empty()) {
    out += "[run=";
    out += run_id;
    out += "] ";
  }
  if (!decision_id.empty()) {
    out += "[decision=";
    out += decision_id;
    out += "] ";
  }
  out += msg;
  return out;
}

}  // namespace

VoidResult init_log(std::string_view dir, std::string_view level) {
  try {
    const std::filesystem::path path = std::filesystem::path(dir) / "qft.log";
    std::filesystem::create_directories(path.parent_path());
    auto sink = std::make_shared<spdlog::sinks::daily_file_sink_mt>(path.string(), 0, 0);
    auto logger = std::make_shared<spdlog::logger>("qft", sink);
    logger->set_pattern("[%Y-%m-%d %H:%M:%S.%e] [%l] %v");
    logger->set_level(spdlog::level::from_str(std::string(level)));
    spdlog::set_default_logger(logger);
    spdlog::set_level(spdlog::level::from_str(std::string(level)));
  } catch (const std::exception& e) {
    return VoidResult::fail(make_error(Status::io_error, e.what(), __FILE__, __LINE__));
  }
  return make_void_ok();
}

void flush_log() {
  if (const auto logger = spdlog::default_logger()) logger->flush();
}

void log_info(std::string_view msg, std::string_view run_id, std::string_view decision_id) {
  spdlog::info(with_ids(msg, run_id, decision_id));
}
void log_warn(std::string_view msg, std::string_view run_id, std::string_view decision_id) {
  spdlog::warn(with_ids(msg, run_id, decision_id));
}
void log_error(std::string_view msg, std::string_view run_id, std::string_view decision_id) {
  spdlog::error(with_ids(msg, run_id, decision_id));
}

}  // namespace qft::core
