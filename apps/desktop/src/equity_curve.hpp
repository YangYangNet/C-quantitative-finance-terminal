#pragma once

#include <QColor>
#include <QVector>
#include <QWidget>

// 资金曲线：只绘制真实账户快照点，不合成演示数据。
class EquityCurve : public QWidget {
  Q_OBJECT
 public:
  explicit EquityCurve(QWidget* parent = nullptr);
  void add_point(qint64 equity_raw);
  void clear();
  void set_colors(const QColor& line, const QColor& background, const QColor& grid,
                  const QColor& text);

 protected:
  void paintEvent(QPaintEvent* event) override;

 private:
  QVector<qint64> points_;
  QColor line_{0x4f, 0x8c, 0xff};
  QColor bg_{0x1b, 0x20, 0x29};
  QColor grid_{0x26, 0x2c, 0x38};
  QColor text_{0x8b, 0x94, 0xa6};
};
