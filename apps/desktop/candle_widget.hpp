#pragma once

#include <qft/storage/bar_store.hpp>

#include <QWidget>

#include <cstddef>
#include <functional>
#include <optional>
#include <vector>

// QPainter 蜡烛图：价格主图 + 成交量副图 + MA5/MA10/MA20 + 十字光标。
// 视窗用整数索引 [first_, first_ + count_)；缩放锚点和拖拽都换算到索引上，
// 指标序列与 bars_ 下标一一对应，所以平移/缩放不会让指标线漂移。
class CandleWidget : public QWidget {
 public:
  explicit CandleWidget(QWidget* parent = nullptr);

  using EarlierBarsCallback =
      std::function<void(qft::storage::TimestampNs before_ns)>;

  // 拖到最左或缩放到最左时请求更早一页；回调在 UI 线程触发。
  void setEarlierBarsCallback(EarlierBarsCallback callback);

  void setBars(std::vector<qft::storage::BarRow> bars);
  // 把更早的一页接到现有数据前面，保持当前视窗仍停在原来的 K 线上。
  void prependBars(std::vector<qft::storage::BarRow> older);
  void setLoading(bool loading) noexcept;

  [[nodiscard]] const std::vector<qft::storage::BarRow>& bars() const noexcept {
    return bars_;
  }
  [[nodiscard]] std::size_t visibleCount() const noexcept { return visible_count_; }
  [[nodiscard]] std::size_t firstIndex() const noexcept { return first_; }
  [[nodiscard]] bool hasBars() const noexcept { return !bars_.empty(); }
  [[nodiscard]] bool loading() const noexcept { return loading_; }

 protected:
  void paintEvent(QPaintEvent* event) override;
  void wheelEvent(QWheelEvent* event) override;
  void mousePressEvent(QMouseEvent* event) override;
  void mouseMoveEvent(QMouseEvent* event) override;
  void mouseReleaseEvent(QMouseEvent* event) override;
  void leaveEvent(QEvent* event) override;
  void resizeEvent(QResizeEvent* event) override;

 private:
  struct PlotBox {
    int left = 0;
    int top = 0;
    int width = 0;
    int price_height = 0;
    int volume_top = 0;
    int volume_height = 0;
  };

  using MaSeries = std::vector<std::optional<double>>;

  [[nodiscard]] PlotBox plotBox() const noexcept;
  [[nodiscard]] double barWidth() const noexcept;
  void clampView() noexcept;
  void recomputeIndicators();
  void requestEarlierIfNeeded(bool hitting_left);
  void drawGrid(QPainter& painter, const PlotBox& box, double min_price, double max_price,
                double max_volume) const;
  void drawCandles(QPainter& painter, const PlotBox& box, double min_price, double max_price,
                   double max_volume) const;
  void drawCrosshair(QPainter& painter, const PlotBox& box) const;
  void drawEmptyState(QPainter& painter) const;
  void drawLoadingState(QPainter& painter) const;

  std::vector<qft::storage::BarRow> bars_;
  MaSeries ma5_;
  MaSeries ma10_;
  MaSeries ma20_;
  std::size_t first_ = 0;
  std::size_t visible_count_ = 240;
  int mouse_x_ = -1;
  int mouse_y_ = -1;
  int pan_start_x_ = 0;
  std::size_t pan_start_first_ = 0;
  bool panning_ = false;
  bool loading_ = false;
  bool earlier_requested_ = false;
  EarlierBarsCallback earlier_callback_;
};
