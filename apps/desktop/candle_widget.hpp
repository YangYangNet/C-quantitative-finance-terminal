#pragma once

#include "chart_math.hpp"
#include "ui/theme/theme.hpp"

#include <qft/storage/bar_store.hpp>

#include <QWidget>

#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <optional>
#include <vector>

// QPainter 蜡烛图：价格主图 + 成交量副图 + MA5/MA10/MA20 + 十字光标。
// 视窗用整数索引 [first_, first_ + count_)；缩放锚点和拖拽都换算到索引上，
// 指标序列与 bars_ 下标一一对应，所以平移/缩放不会让指标线漂移。
class CandleWidget : public QWidget {
 public:
  explicit CandleWidget(QWidget* parent = nullptr);
  explicit CandleWidget(const ThemeTokens& tokens, QWidget* parent = nullptr);

  // 颜色由 ThemeTokens 驱动，图表模块不保留色值字面量。
  void setTheme(const ThemeTokens& tokens);

  // 指标与副图开关：顶栏工具栏的 MA / VOL 按钮直接驱动，隐藏时不留空白。
  void setMaVisible(bool visible) noexcept {
    ma_visible_ = visible;
    update();
  }
  void setVolumeVisible(bool visible) noexcept {
    volume_visible_ = visible;
    update();
  }
  // 图表左上角的 MA 图例：外置头栏显示数值后关掉，避免同一组数字出现两次。
  void setLegendVisible(bool visible) noexcept {
    legend_visible_ = visible;
    update();
  }

  // 十字光标命中的 bar 下标（相对 bars_），离开图表或没有数据时回调 -1。
  using HoverCallback = std::function<void(int bar_index)>;
  void setHoverCallback(HoverCallback callback) { hover_callback_ = std::move(callback); }

  using EarlierBarsCallback =
      std::function<void(qft::storage::TimestampNs before_ns)>;

  // 拖到最左或缩放到最左时请求更早一页；回调在 UI 线程触发。
  void setEarlierBarsCallback(EarlierBarsCallback callback);
  // 已加载多少根后允许向前翻页（与数据层每页根数对齐）。
  void setPagingThreshold(std::size_t threshold) noexcept { paging_threshold_ = threshold; }

  void setBars(std::vector<qft::storage::BarRow> bars);
  // 把更早的一页接到现有数据前面，保持当前视窗仍停在原来的 K 线上。
  void prependBars(std::vector<qft::storage::BarRow> older);
  // 实时末根更新：同 ts 则替换，新 ts 则追加。只重算末根 MA，不 invalidateLod、不触发
  // 全量 rebuild，供 30Hz 快照驱动（step=1 立即反映，粗层下次重建时跟上）。
  void updateLastBar(const qft::storage::BarRow& bar);
  // 断网缺口：按 bar 时间戳在图上画灰色竖带。切周期/合约时清空。
  void addGap(std::int64_t start_ns, std::int64_t end_ns);
  void clearGaps() noexcept { gaps_.clear(); }
  // 翻页返回 0 行或失败后调用：清掉"已请求"标记，让用户还能继续往前翻。
  void resetEarlierRequest() noexcept { earlier_requested_ = false; }
  void setLoading(bool loading) noexcept;

  // 交互收尾：Home/End 跳最早/最新；双击复位默认档位；缩放到全部数据。
  void jumpToEarliest();
  void jumpToLatest();
  void resetView();
  void zoomToAll();

  [[nodiscard]] const std::deque<qft::storage::BarRow>& bars() const noexcept {
    return bars_;
  }
  [[nodiscard]] std::size_t visibleCount() const noexcept { return visible_count_; }
  [[nodiscard]] std::size_t firstIndex() const noexcept { return first_; }
  [[nodiscard]] bool hasBars() const noexcept { return !bars_.empty(); }
  [[nodiscard]] bool loading() const noexcept { return loading_; }

  // 供 --bench-lod 使用：直接设定视窗并离屏绘制，统计每帧耗时。
  void setBenchmarkView(std::size_t first, std::size_t count) noexcept {
    first_ = bars_.empty() ? 0 : std::min(first, bars_.size() - 1);
    visible_count_ = qft::chart::clamp_visible(count, bars_.size(), 1, bars_.size());
  }

 protected:
  void paintEvent(QPaintEvent* event) override;
  void wheelEvent(QWheelEvent* event) override;
  void mousePressEvent(QMouseEvent* event) override;
  void mouseMoveEvent(QMouseEvent* event) override;
  void mouseReleaseEvent(QMouseEvent* event) override;
  void mouseDoubleClickEvent(QMouseEvent* event) override;
  void keyPressEvent(QKeyEvent* event) override;
  void leaveEvent(QEvent* event) override;
  void resizeEvent(QResizeEvent* event) override;

 private:
  ThemeTokens t_;

  struct PlotBox {
    int left = 0;
    int top = 0;
    int width = 0;
    int price_height = 0;
    int volume_top = 0;
    int volume_height = 0;
  };

  // deque：前置旧页时 push_front + 只重算前 added+period-1 个窗口，
  // 不再整体右移 100 万个 optional。
  using MaSeries = std::deque<std::optional<double>>;

  // 金字塔的一层：step 根原始 bar 合成一根，价格用定点 raw 值避免浮点误差。
  struct LodBar {
    qft::storage::TimestampNs ts = 0;
    qft::storage::TimestampNs close_ts = 0;
    std::int64_t open = 0;
    std::int64_t high = 0;
    std::int64_t low = 0;
    std::int64_t close = 0;
    std::int64_t volume = 0;
  };
  struct LodLevel {
    std::vector<LodBar> bars;
    bool built = false;
  };

  [[nodiscard]] PlotBox plotBox() const noexcept;
  // 鼠标命中的 bar 下标；不在绘图区内返回 -1。头栏 OHLC 与十字光标共用。
  [[nodiscard]] int hoveredBarIndex() const;
  [[nodiscard]] double barWidth() const noexcept;
  void clampView() noexcept;
  // 懒构建：只为当前 step 需要的层生成数据；新数据 prepend 后旧层失效。
  void ensureLod(std::size_t step);
  void invalidateLod() noexcept;
  [[nodiscard]] LodBar lodBar(std::size_t raw_index, std::size_t step) const noexcept;
  void recomputeIndicators();
  // 只重算序列末尾 period-1 个 MA 值（实时末根更新用，O(period)）。
  void refreshTailSma(MaSeries& series, std::size_t period);
  // 前置 older 根后增量更新 MA：deque 头部扩 added 位，只重算前 added+period-1 个窗口。
  void prependSma(MaSeries& series, std::size_t period, std::size_t added);
  void requestEarlierIfNeeded(bool hitting_left);
  void drawGrid(QPainter& painter, const PlotBox& box, double min_price, double max_price,
                double max_volume) const;
  void drawGaps(QPainter& painter, const PlotBox& box) const;
  void drawCandles(QPainter& painter, const PlotBox& box, double min_price, double max_price,
                   double max_volume, std::size_t bucket_step) const;
  void drawLastPrice(QPainter& painter, const PlotBox& box, double min_price,
                     double max_price) const;
  void drawCrosshair(QPainter& painter, const PlotBox& box, double min_price,
                     double max_price) const;
  void drawEmptyState(QPainter& painter) const;
  void drawLoadingState(QPainter& painter) const;

  std::deque<qft::storage::BarRow> bars_;
  struct FeedGap {
    std::int64_t start_ns = 0;
    std::int64_t end_ns = 0;
  };
  std::vector<FeedGap> gaps_;
  MaSeries ma5_;
  MaSeries ma10_;
  MaSeries ma20_;
  // lod_levels_[i] 的桶宽是 2^(i+1)；step=1 时直接读 bars_。
  std::vector<LodLevel> lod_levels_;
  std::size_t first_ = 0;
  std::size_t visible_count_ = 240;
  int mouse_x_ = -1;
  int mouse_y_ = -1;
  int pan_start_x_ = 0;
  std::size_t pan_start_first_ = 0;
  bool panning_ = false;
  bool loading_ = false;
  bool earlier_requested_ = false;
  bool ma_visible_ = true;
  bool volume_visible_ = true;
  bool legend_visible_ = true;
  std::size_t paging_threshold_ = 5000;
  EarlierBarsCallback earlier_callback_;
  HoverCallback hover_callback_;
};
