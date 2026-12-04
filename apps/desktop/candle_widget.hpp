#pragma once

#include <qft/storage/bar_store.hpp>

#include <QWidget>

#include <cstddef>
#include <vector>

// M2 第一步的 QPainter 蜡烛图：价格主图 + 成交量副图 + 十字光标。
// 视窗用整数索引 [first_, first_ + count_)，缩放锚点和拖拽都换算到索引上。
class CandleWidget : public QWidget {
 public:
  explicit CandleWidget(QWidget* parent = nullptr);

  void setBars(std::vector<qft::storage::BarRow> bars);
  [[nodiscard]] const std::vector<qft::storage::BarRow>& bars() const noexcept {
    return bars_;
  }
  [[nodiscard]] std::size_t visibleCount() const noexcept { return visible_count_; }
  [[nodiscard]] std::size_t firstIndex() const noexcept { return first_; }
  [[nodiscard]] bool hasBars() const noexcept { return !bars_.empty(); }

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

  [[nodiscard]] PlotBox plotBox() const noexcept;
  [[nodiscard]] double barWidth() const noexcept;
  void clampView() noexcept;
  void drawGrid(QPainter& painter, const PlotBox& box, double min_price, double max_price,
                double max_volume) const;
  void drawCandles(QPainter& painter, const PlotBox& box, double min_price, double max_price,
                   double max_volume) const;
  void drawCrosshair(QPainter& painter, const PlotBox& box) const;
  void drawEmptyState(QPainter& painter) const;

  std::vector<qft::storage::BarRow> bars_;
  std::size_t first_ = 0;
  std::size_t visible_count_ = 240;
  int mouse_x_ = -1;
  int mouse_y_ = -1;
  int pan_start_x_ = 0;
  std::size_t pan_start_first_ = 0;
  bool panning_ = false;
};
