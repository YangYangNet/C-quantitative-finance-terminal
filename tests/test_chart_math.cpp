#include <gtest/gtest.h>

#include <chart_math.hpp>

#include <cstddef>

namespace {

TEST(ChartMath, FewBarsDoNotTriggerInvalidClamp) {
  // bars 只有 3 根时 min_visible(20) > hi，旧版 std::clamp 是 UB。
  EXPECT_EQ(qft::chart::clamp_visible(240, 3, 20, 1000), 3u);
  EXPECT_EQ(qft::chart::clamp_visible(240, 0, 20, 1000), 0u);
  const auto window = qft::chart::zoom_window(0, 3, 0.5, 1.25, 3, 20, 1000);
  EXPECT_EQ(window.first, 0u);
  EXPECT_EQ(window.count, 3u);
}

TEST(ChartMath, ZoomKeepsMouseAnchorFixed) {
  const std::size_t first = 100;
  const std::size_t count = 100;
  const double ratio = 0.5;
  const auto window = qft::chart::zoom_window(first, count, ratio, 0.5, 10000, 20, 1000);
  EXPECT_EQ(window.count, 50u);
  EXPECT_EQ(window.first, 125u);
  EXPECT_DOUBLE_EQ(static_cast<double>(window.first) + ratio * window.count,
                   static_cast<double>(first) + ratio * count);
}

TEST(ChartMath, ZoomOutAtRightEdgeStaysInBounds) {
  const auto window = qft::chart::zoom_window(900, 100, 1.0, 2.0, 1000, 20, 1000);
  // 鼠标在最右端，以右边缘为锚点放大视窗：first 前移但右边界仍落在数据末端。
  EXPECT_EQ(window.first, 800u);
  EXPECT_EQ(window.count, 200u);
  EXPECT_EQ(window.first + window.count, 1000u);
}

TEST(ChartMath, PanClampsToDataBounds) {
  EXPECT_EQ(qft::chart::pan_first(0, -10, 100, 1000), 0u);
  EXPECT_EQ(qft::chart::pan_first(0, 50, 100, 1000), 50u);
  EXPECT_EQ(qft::chart::pan_first(500, -1000, 100, 1000), 0u);
  EXPECT_EQ(qft::chart::pan_first(500, 1000, 100, 1000), 900u);
  // 数据比一屏还少时只有一个视窗位置。
  EXPECT_EQ(qft::chart::pan_first(0, 10, 100, 3), 0u);
}

}  // namespace
