#include "equity_curve.hpp"

#include <QPainter>
#include <QPainterPath>
#include <QPaintEvent>

#include <algorithm>

#include "qft/core/decimal.hpp"

EquityCurve::EquityCurve(QWidget* parent) : QWidget(parent) {
  setMinimumHeight(62);
  setMaximumHeight(74);
}

void EquityCurve::add_point(qint64 equity_raw) {
  if (!points_.isEmpty() && points_.last() == equity_raw) return;
  points_.push_back(equity_raw);
  if (points_.size() > 1200) points_.remove(0, points_.size() - 1200);
  update();
}

void EquityCurve::clear() {
  points_.clear();
  update();
}

void EquityCurve::set_colors(const QColor& line, const QColor& background, const QColor& grid,
                             const QColor& text) {
  line_ = line;
  bg_ = background;
  grid_ = grid;
  text_ = text;
  update();
}

void EquityCurve::paintEvent(QPaintEvent* event) {
  (void)event;
  QPainter p(this);
  p.setRenderHint(QPainter::Antialiasing, true);
  const QRectF r = rect().adjusted(1, 1, -1, -1);
  p.setPen(QPen(grid_, 1));
  p.setBrush(bg_);
  p.drawRoundedRect(r, 4, 4);

  if (points_.size() < 2) {
    p.setPen(text_);
    p.drawText(r, Qt::AlignCenter, "资金曲线（满 2 个快照后绘制）");
    return;
  }
  qint64 lo = points_.first();
  qint64 hi = lo;
  for (qint64 v : points_) {
    lo = std::min(lo, v);
    hi = std::max(hi, v);
  }
  if (hi == lo) {
    hi += 1;
    lo -= 1;
  }
  const double pad = (hi - lo) * 0.08;
  const double ylo = static_cast<double>(lo) - pad;
  const double yhi = static_cast<double>(hi) + pad;
  const QRectF area = r.adjusted(6, 6, -6, -14);
  const double n = static_cast<double>(points_.size() - 1);

  QPainterPath path;
  for (int i = 0; i < points_.size(); ++i) {
    const double x = area.left() + area.width() * static_cast<double>(i) / n;
    const double y =
        area.bottom() - (static_cast<double>(points_[i]) - ylo) / (yhi - ylo) * area.height();
    if (i == 0) {
      path.moveTo(x, y);
    } else {
      path.lineTo(x, y);
    }
  }
  p.setPen(QPen(line_, 1.6));
  p.drawPath(path);

  p.setPen(text_);
  QFont f = font();
  f.setPointSizeF(std::max(7.0, f.pointSizeF() - 1.0));
  p.setFont(f);
  const QString label =
      QString::fromStdString(qft::core::Decimal::from_raw(points_.last()).to_string(2));
  p.drawText(QRectF(r.left() + 6, r.bottom() - 15, r.width() - 12, 13),
             Qt::AlignRight | Qt::AlignVCenter, label);
}
