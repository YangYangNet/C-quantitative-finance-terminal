#pragma once

#include <cstddef>
#include <cstdint>

#include "qft/core/result.hpp"
#include "qft/core/types.hpp"

namespace qft::core {

// 确定性逻辑时钟：时间只由外部事件注入（录制回放用事件时间，实时沙盒用行情时间）。
// 此类不访问 std::chrono::system_clock；任何决策代码都必须通过它取时间。
class LogicClock {
 public:
  // 时间必须单调不减；回退 timestamp 视为错误，防止乱序行情改写已发生事件。
  [[nodiscard]] VoidResult advance(Timestamp ts) noexcept;

  [[nodiscard]] Timestamp now() const noexcept { return now_; }
  [[nodiscard]] std::uint64_t sequence() const noexcept { return sequence_; }

 private:
  Timestamp now_{0};
  std::uint64_t sequence_{0};
};

}  // namespace qft::core
