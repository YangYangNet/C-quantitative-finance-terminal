#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <utility>

namespace qft::chart {

struct Window {
  std::size_t first = 0;
  std::size_t count = 0;
};

// 可见根数：数据不足 kMinVisible 时用实际根数做上界，避免 std::clamp(lo > hi) 的 UB。
inline std::size_t clamp_visible(std::size_t requested, std::size_t available,
                                 std::size_t min_visible, std::size_t max_visible) noexcept {
  if (available == 0) return 0;
  const std::size_t upper = std::min(max_visible, available);
  const std::size_t lower = std::min(min_visible, upper);
  return std::clamp(requested, lower, upper);
}

// 以鼠标所在的比例位置为锚点缩放：锚点对应的数据下标在缩放前后保持不变。
inline Window zoom_window(std::size_t first, std::size_t count, double ratio, double factor,
                          std::size_t available, std::size_t min_visible,
                          std::size_t max_visible) noexcept {
  const std::size_t wanted_count = static_cast<std::size_t>(
      std::llround(static_cast<double>(count) * factor));
  const std::size_t new_count =
      clamp_visible(wanted_count, available, min_visible, max_visible);
  if (new_count == 0) return {};
  const double anchor = static_cast<double>(first) + ratio * static_cast<double>(count);
  const double wanted_first = anchor - ratio * static_cast<double>(new_count);
  const std::int64_t max_first = static_cast<std::int64_t>(available - new_count);
  const auto clamped = std::clamp<std::int64_t>(std::llround(wanted_first), 0, max_first);
  return {static_cast<std::size_t>(clamped), new_count};
}

// 拖拽平移：shift > 0 表示向更早的数据移动。
inline std::size_t pan_first(std::size_t start_first, std::int64_t shift, std::size_t count,
                             std::size_t available) noexcept {
  if (available <= count) return 0;
  const std::int64_t raw = static_cast<std::int64_t>(start_first) + shift;
  const std::int64_t max_first = static_cast<std::int64_t>(available - count);
  return static_cast<std::size_t>(std::clamp<std::int64_t>(raw, 0, max_first));
}

}  // namespace qft::chart
