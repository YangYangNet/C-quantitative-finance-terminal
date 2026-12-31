#pragma once

#include <QHash>
#include <QString>
#include <QVector>
#include <QWidget>

#include "events.hpp"

// 自绘 K 线：真实封口 Bar、成交量、MA5/MA20 与虚拟成交标记（B 买 / S 卖）。
class CandleChart : public QWidget {
  Q_OBJECT
 public:
  explicit CandleChart(QWidget* parent = nullptr);

  void set_symbol(const QString& symbol);
  [[nodiscard]] QString symbol() const { return symbol_; }
  void add_bar(const BarEvent& bar);
  void add_marker(const QString& symbol, qint64 ts, qint64 price_raw, bool buy);
  void clear_markers();

 protected:
  void paintEvent(QPaintEvent* event) override;

 private:
  struct Marker {
    qint64 ts{0};
    qint64 price_raw{0};
    bool buy{true};
  };

  QString symbol_;
  QHash<QString, QVector<BarEvent>> bars_;
  QHash<QString, QVector<Marker>> markers_;
};
