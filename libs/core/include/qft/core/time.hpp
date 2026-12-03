#pragma once

#include <chrono>
#include <compare>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "qft/core/result.hpp"

namespace qft::core {

// 时间只有一种表示：Unix epoch 起的 UTC 纳秒。本地时间只在边界转换。
using Timestamp = std::chrono::sys_time<std::chrono::nanoseconds>;
inline constexpr Timestamp kEpoch{};

struct TradingDay {
  std::chrono::year_month_day date{};
  friend bool operator==(const TradingDay&, const TradingDay&) noexcept = default;
  friend auto operator<=>(const TradingDay&, const TradingDay&) noexcept = default;

  [[nodiscard]] std::string to_string() const noexcept;
  static Result<TradingDay> parse(std::string_view text) noexcept;
};

// 交易日历：规则集中在这里，业务代码不写 `if (hour >= 21)`。
// utc_offset：交易所本地时间 = UTC + 该偏移（中国期货为 +08:00）。
// cutover_hour：本地时间达到该小时后归入下一交易日。
// holidays：休市日，交易日顺延至下一个开市日。
struct TradingCalendar {
  std::chrono::minutes utc_offset{std::chrono::hours{8}};
  int cutover_hour{21};
  bool skip_weekends{true};
  std::vector<TradingDay> holidays{};
};

// M0 最小合约标识：参考数据在 M3 落地，这里只承载"夜盘切换点覆盖"能力。
struct Instrument {
  std::uint32_t id{0};
  int cutover_hour_override{-1};  // >= 0 时覆盖 calendar.cutover_hour
};

// 夜盘归属：交易所本地时间达到 cutover_hour（含）的成交计入下一交易日；
// 随后按周末与节假日顺延。入参 ts 始终是 UTC。
[[nodiscard]] TradingDay trading_day_of(Timestamp ts, const TradingCalendar& cal,
                                        const Instrument& inst = {}) noexcept;
// 便捷重载：默认中国期货日历（UTC+8、21:00 切换、跳周末、无节假日）。
[[nodiscard]] TradingDay trading_day_of(Timestamp ts) noexcept;

[[nodiscard]] std::string to_iso8601(Timestamp ts) noexcept;

}  // namespace qft::core
