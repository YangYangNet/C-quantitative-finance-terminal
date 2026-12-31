#pragma once

#include <QColor>
#include <QElapsedTimer>
#include <QHash>
#include <QPointF>
#include <QRectF>
#include <QString>
#include <QVector>
#include <QWidget>

#include "events.hpp"

// 自绘 K 线：真实封口 Bar、成交量、MA5/MA20、缺口标记、缩放/平移/十字光标、
// LOD 降采样与虚拟成交标记（点击标记查看完整决策记录）。
class CandleChart : public QWidget {
  Q_OBJECT
 public:
  explicit CandleChart(QWidget* parent = nullptr);

  void set_symbol(const QString& symbol);
  [[nodiscard]] QString symbol() const { return symbol_; }
  void add_bar(const BarEvent& bar);
  // 启动/切换周期时用真实历史已封口 Bar 整批替换该标的的 K 线（不触碰成交标记）。
  void set_history(const QString& symbol, const QVector<BarEvent>& bars);
  void add_marker(const QString& symbol, const QString& decision_id, qint64 ts, qint64 price_raw,
                  bool buy);
  void clear_markers();
  void reset_session();

  void set_timeframe(const QString& timeframe);
  void set_theme(bool dark, const QColor& up, const QColor& down);
  void set_show_ma(bool show) {
    show_ma_ = show;
    update();
  }
  void set_show_volume(bool show) {
    show_volume_ = show;
    update();
  }
  void set_show_grid(bool show) {
    show_grid_ = show;
    update();
  }
  // 是否在图上绘制缺口/质量标记竖线（缺口处均线始终断开，不画假连线）。
  void set_show_gap(bool show) {
    show_gap_ = show;
    update();
  }
  void set_adjust(const QString& mode, double factor);
  [[nodiscard]] double fps() const { return fps_; }
  [[nodiscard]] int visible_bars() const { return visible_bars_; }
  [[nodiscard]] bool show_ma() const { return show_ma_; }
  [[nodiscard]] bool show_volume() const { return show_volume_; }
  [[nodiscard]] bool show_grid() const { return show_grid_; }
  [[nodiscard]] bool show_gap() const { return show_gap_; }
  [[nodiscard]] const QColor& up_color() const { return up_color_; }

 signals:
  void markerClicked(const QString& decisionId);

 protected:
  void paintEvent(QPaintEvent* event) override;
  void wheelEvent(QWheelEvent* event) override;
  void mousePressEvent(QMouseEvent* event) override;
  void mouseMoveEvent(QMouseEvent* event) override;
  void mouseReleaseEvent(QMouseEvent* event) override;
  void leaveEvent(QEvent* event) override;

 private:
  struct Marker {
    QString decision_id;
    qint64 ts{0};
    qint64 price_raw{0};
    bool buy{true};
  };
  struct Hit {
    QRectF rect;
    QString decision_id;
  };

  [[nodiscard]] qint64 timeframe_ns() const;

  QString symbol_;
  QString timeframe_{QStringLiteral("m1")};
  QString adjust_mode_{QStringLiteral("不复权")};
  double adjust_factor_{1.0};
  QHash<QString, QVector<BarEvent>> bars_;
  QHash<QString, QVector<Marker>> markers_;

  bool dark_{true};
  QColor up_color_{0xe5, 0x48, 0x4d};
  QColor down_color_{0x30, 0xa4, 0x6c};
  QColor bg_color_{0x12, 0x15, 0x1b};
  QColor grid_color_{0x22, 0x27, 0x31};
  QColor text_color_{0xd7, 0xdc, 0xe5};
  QColor muted_color_{0x8b, 0x94, 0xa6};
  bool show_ma_{true};
  bool show_volume_{true};
  bool show_grid_{true};
  bool show_gap_{true};

  int visible_bars_{90};
  int pan_offset_{0};
  bool dragging_{false};
  QPointF drag_start_;
  int drag_start_pan_{0};
  bool crosshair_on_{false};
  QPointF crosshair_pos_;
  QRectF last_area_;
  double last_step_{1.0};
  QVector<Hit> marker_hits_;

  QElapsedTimer fps_timer_;
  int frames_{0};
  double fps_{0.0};
};
