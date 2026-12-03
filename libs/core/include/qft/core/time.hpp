#pragma once

#include <chrono>
#include <compare>
#include <string>
#include <string_view>

#include "qft/core/result.hpp"

namespace qft::core {

using Timestamp = std::chrono::sys_time<std::chrono::nanoseconds>;
inline constexpr Timestamp kEpoch{};

struct TradingDay {
  std::chrono::year_month_day date{};
  friend auto operator<=>(const TradingDay&, const TradingDay&) noexcept = default;

  [[nodiscard]] std::string to_string() const noexcept;
  static Result<TradingDay> parse(std::string_view text) noexcept;
};

// 夜盘归属：cutover_hour 之后（含）的成交计入下一个交易日；默认跳过周末。
// 入参按交易所本地时间解释（调用方负责时区转换）。
[[nodiscard]] TradingDay trading_day_of(Timestamp ts, int cutover_hour = 21,
                                        bool skip_weekends = true) noexcept;

[[nodiscard]] std::string to_iso8601(Timestamp ts) noexcept;

}  // namespace qft::core
