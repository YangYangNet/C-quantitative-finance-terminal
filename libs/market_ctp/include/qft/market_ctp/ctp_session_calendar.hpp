#pragma once

#include <qft/core/result.hpp>

#include <chrono>
#include <filesystem>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

// CTP 静默判定用的交易时段表。优先用 M1 的 calendars.parquet/sessions_json；
// 没加载到日历时退回中国期货默认时段，宁可当成活跃也不要误报 Idle。
namespace qft::market_ctp {

struct CtpSessionWindow {
  std::string start;  // "HH:MM"
  std::string end;    // "HH:MM"，end < start 表示跨午夜夜盘
};

class CtpSessionCalendar {
 public:
  CtpSessionCalendar();

  [[nodiscard]] static qft::core::Result<CtpSessionCalendar> from_storage(
      const std::filesystem::path& data_root, const std::string& exchange);

  // action_day 是 CTP ActionDay（自然日），update_time 是 CTP UpdateTime。
  [[nodiscard]] bool is_active(std::string_view action_day,
                               std::string_view update_time) const noexcept;

  // 空闲判定必须用当前墙钟（Asia/Shanghai），不能用最后一条 tick 的时间：
  // 15:00 静默断线后若按 tick 时间判休市，会永远不重连、整个夜盘无数据。
  [[nodiscard]] bool is_active_at(
      std::chrono::system_clock::time_point now) const noexcept;
  [[nodiscard]] bool is_idle(std::string_view action_day,
                             std::string_view update_time) const noexcept {
    return !is_active(action_day, update_time);
  }

 private:
  std::unordered_map<std::string, std::vector<CtpSessionWindow>> windows_by_day_;
  std::vector<CtpSessionWindow> default_windows_;
};

}  // namespace qft::market_ctp
