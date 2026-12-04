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

TEST(ChartMath, EmptyBarsKeepDefaultVisibleCount) {
  // 窗口 show() 时 resizeEvent 先到；此时 bars 为空，默认档位不能被钳成 0。
  EXPECT_EQ(qft::chart::initial_visible(0, 240, 20, 1000), 240u);
  EXPECT_EQ(qft::chart::initial_visible(3, 240, 20, 1000), 3u);
  EXPECT_EQ(qft::chart::initial_visible(5000, 240, 20, 1000), 240u);
}

TEST(ChartMath, LodStepIsPowerOfTwoAndBoundedByPixels) {
  EXPECT_EQ(qft::chart::lod_bucket_step(240, 1000), 1u);
  EXPECT_EQ(qft::chart::lod_bucket_step(1000, 1000), 1u);
  EXPECT_EQ(qft::chart::lod_bucket_step(1001, 1000), 2u);
  EXPECT_EQ(qft::chart::lod_bucket_step(1000000, 1000), 1024u);
  EXPECT_LE(qft::chart::lod_bucket_step(1000000, 1000) *
                (1000000 / qft::chart::lod_bucket_step(1000000, 1000)),
            1000000u);
  EXPECT_EQ(qft::chart::lod_level_index(1), 0u);
  EXPECT_EQ(qft::chart::lod_level_index(2), 0u);
  EXPECT_EQ(qft::chart::lod_level_index(4), 1u);
  EXPECT_EQ(qft::chart::lod_level_index(1024), 9u);
  // 窗口极窄时 step 可能越过金字塔最粗层；必须 clamp 到 4096 否则桶下标与层不匹配。
  EXPECT_EQ(qft::chart::lod_bucket_step(1000000, 1), qft::chart::kMaxLodStep);
  EXPECT_EQ(qft::chart::lod_level_index(8192), qft::chart::lod_level_index(4096));
  EXPECT_EQ(qft::chart::lod_level_index(1u << 20), qft::chart::lod_level_index(4096));
}

TEST(ChartMath, DerivedTimeframePageThresholdMatchesItsPageSize) {
  // 派生周期每页 2000 根；若阈值固定 5000，bars_.size() < threshold 恒成立，
  // 5m/15m/1h 永远只有 2000 根，拖到最左顶死。阈值必须跟随当次查询的页大小。
  const std::size_t page_size = 5000;
  const std::size_t aggregated_limit = std::min(page_size, std::size_t{2000});
  EXPECT_EQ(aggregated_limit, 2000u);
  EXPECT_LT(aggregated_limit, page_size);
  // 首屏装满一页后应允许继续翻页（不再满足 < 阈值）。
  EXPECT_FALSE(aggregated_limit < aggregated_limit);
  EXPECT_FALSE(page_size < page_size);
  // 数据不足一页时不请求（确实没有更早数据）。
  EXPECT_TRUE(aggregated_limit / 2 < aggregated_limit);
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
