#pragma once

#include <qft/core/result.hpp>

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace qft::storage {

// M1 参考数据：三张全量快照，落在 data_root/reference/ 下。
// 日期统一用 YYYY-MM-DD 字符串（交易所口径），价格相关整数沿用 bars 的 1e-8 定点。

enum class ReferenceKind { instruments, calendars, actions };

struct InstrumentRow {
  std::string symbol;
  std::string exchange;
  std::string name;
  std::string product;
  std::int64_t multiplier = 0;
  std::int64_t tick_size = 0;  // 1e-8 定点
  std::string valid_from;
  std::string valid_to;  // 空串表示仍在上市
};

struct CalendarRow {
  std::string exchange;
  std::string trade_date;
  bool is_trading_day = false;
  std::string sessions_json;
  std::string note;
};

struct CorporateActionRow {
  std::string symbol;
  std::string ex_date;
  std::string kind;  // split | dividend
  std::int64_t value = 0;  // dividend：每股现金（1e-8 定点）
  std::int64_t ratio = 0;  // split：拆分比例（整数倍）
  std::string note;
};

struct AdjustmentInfo {
  double split_factor = 1.0;  // 截至 as_of 的所有 split 比例之积
  std::int64_t cash_dividend = 0;  // 截至 as_of 的现金分红合计（1e-8 定点）
};

// 默认拒绝空表，避免只有表头的 CSV 把已有快照覆盖成空；确实要清空时传 allow_empty=true。
[[nodiscard]] qft::core::Result<void> import_reference_csv(
    ReferenceKind kind, const std::filesystem::path& csv_file,
    const std::filesystem::path& data_root, bool allow_empty = false);

[[nodiscard]] qft::core::Result<std::vector<InstrumentRow>> load_instruments(
    const std::filesystem::path& data_root);

[[nodiscard]] qft::core::Result<std::vector<CalendarRow>> load_calendar(
    const std::filesystem::path& data_root, const std::string& exchange);

[[nodiscard]] qft::core::Result<std::vector<CorporateActionRow>> load_corporate_actions(
    const std::filesystem::path& data_root, const std::string& symbol);

enum class CalendarDayStatus { trading, non_trading, not_covered };

// 日历三态：交易日 / 明确非交易日 / 日历未覆盖。M3 回测用 not_covered 触发补数据。
[[nodiscard]] qft::core::Result<CalendarDayStatus> calendar_day_status(
    const std::filesystem::path& data_root, const std::string& exchange,
    const std::string& trade_date);

// 兼容旧调用：日历里没有该日期时按非交易日处理（不报错）。
[[nodiscard]] qft::core::Result<bool> is_trading_day(
    const std::filesystem::path& data_root, const std::string& exchange,
    const std::string& trade_date);

// 截至 ex_date <= as_of 的拆分比例与累计现金分红。
[[nodiscard]] qft::core::Result<AdjustmentInfo> adjustment_info(
    const std::filesystem::path& data_root, const std::string& symbol,
    const std::string& as_of);

[[nodiscard]] std::string reference_file_name(ReferenceKind kind);

}  // namespace qft::storage
