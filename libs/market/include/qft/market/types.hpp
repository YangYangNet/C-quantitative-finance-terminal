#pragma once

#include <cstdint>
#include <string>

#include "qft/core/types.hpp"

namespace qft::market {

// 质量标记可组合；任何标记都不触发插值或改价，只供下游拒绝或披露。
enum class QualityFlag : std::uint16_t {
  none = 0,
  duplicate = 1 << 0,
  out_of_order = 1 << 1,
  stale = 1 << 2,
  gap = 1 << 3,
  anomalous_jump = 1 << 4
};

constexpr QualityFlag operator|(QualityFlag a, QualityFlag b) noexcept {
  return static_cast<QualityFlag>(static_cast<std::uint16_t>(a) |
                                  static_cast<std::uint16_t>(b));
}
constexpr bool has_flag(std::uint16_t flags, QualityFlag f) noexcept {
  return (flags & static_cast<std::uint16_t>(f)) != 0;
}

enum class Timeframe { m1, m5, m15, h1, d1 };

// 归一化逐笔/快照行情：UTC 纳秒、定点价格与金额。
struct Quote {
  core::Timestamp ts{0};  // 交易所/行情源时间，UTC 纳秒
  std::string symbol;     // 如 "sh600519" / "sz000001"
  core::Price last{};
  core::Price prev_close{};
  core::Price open{};
  core::Price high{};
  core::Price low{};
  std::int64_t volume_lots{0};  // 手
  core::Money turnover{};       // 元
  std::uint16_t quality{0};     // QualityFlag 组合
};

struct Bar {
  core::Timestamp ts{0};  // 周期起始时间，UTC 纳秒
  std::string symbol;
  core::Price open{};
  core::Price high{};
  core::Price low{};
  core::Price close{};
  std::int64_t volume_lots{0};
  std::uint16_t quality{0};  // 区间内出现过的质量标记
};

[[nodiscard]] constexpr std::int64_t timeframe_ns(Timeframe tf) noexcept {
  constexpr std::int64_t kMin = 60'000'000'000LL;
  switch (tf) {
    case Timeframe::m1: return kMin;
    case Timeframe::m5: return 5 * kMin;
    case Timeframe::m15: return 15 * kMin;
    case Timeframe::h1: return 60 * kMin;
    case Timeframe::d1: return 1440 * kMin;
  }
  return kMin;
}

}  // namespace qft::market
