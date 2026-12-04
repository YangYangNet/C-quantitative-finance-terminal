#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <utility>

namespace qft::chart {

// LOD 金字塔最粗桶宽：rebuildLod 只建到 2^12=4096。任何 step 都不能越过它，
// 否则 lodBar 会按更大的 step 算桶下标、却只能取到最粗层的桶，画出来只剩几根。
inline constexpr std::size_t kMaxLodStep = 4096;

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

// 一批新数据到达时的首屏档位。available==0 时仍返回默认档位：窗口 show() 早于
// 数据到达，resizeEvent 不能把默认 240 钳成 0，否则数据到了只剩 20 根可见。
inline std::size_t initial_visible(std::size_t available, std::size_t default_count,
                                   std::size_t min_visible, std::size_t max_visible) noexcept {
  if (available == 0) return default_count;
  return clamp_visible(default_count, available, min_visible, max_visible);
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

// LOD 桶步长：把 count 根原始 bar 压到不超过 pixel_budget 个桶，
// 取 2 的幂以便复用金字塔层级。绘制复杂度因而与像素数同阶。
inline std::size_t lod_bucket_step(std::size_t count, std::size_t pixel_budget) noexcept {
  if (pixel_budget == 0 || count <= pixel_budget) return 1;
  std::size_t step = 1;
  while (count / step > pixel_budget) step <<= 1;
  // 窗口极窄时 step 可能超过金字塔最粗层；clamp 到 4096 保证桶下标与层数据匹配。
  return std::min(step, kMaxLodStep);
}

// step -> 金字塔层级。step=1 表示直接用原始 bars_，层级从 step=2 开始。
inline std::size_t lod_level_index(std::size_t step) noexcept {
  step = std::min(step, kMaxLodStep);
  if (step <= 1) return 0;
  std::size_t level = 0;
  while ((std::size_t{1} << (level + 1)) < step) ++level;
  return level;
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
