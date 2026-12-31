#include "candle_chart.hpp"

#include <QFontMetrics>
#include <QPainter>
#include <QPainterPath>
#include <QPaintEvent>
#include <QPen>

#include <algorithm>
#include <cmath>

#include "qft/core/decimal.hpp"
#include "qft/core/types.hpp"

namespace {

constexpr int kMaxBars = 120;
constexpr int kRightAxis = 68;

QColor up_color() { return QColor(0xe5, 0x48, 0x4d); }
QColor down_color() { return QColor(0x30, 0xa4, 0x6c); }

QString fmt_price(qint64 raw) {
  return QString::fromStdString(qft::core::price_from_raw(raw).v.to_string(2));
}

}  // namespace

CandleChart::CandleChart(QWidget* parent) : QWidget(parent) {
  setMinimumSize(480, 260);
  setAutoFillBackground(false);
}

void CandleChart::set_symbol(const QString& symbol) {
  symbol_ = symbol;
  update();
}

void CandleChart::add_bar(const BarEvent& bar) {
  auto& list = bars_[bar.symbol];
  list.push_back(bar);
  if (list.size() > 2000) list.remove(0, list.size() - 2000);
  if (bar.symbol == symbol_) update();
}

void CandleChart::add_marker(const QString& symbol, qint64 ts, qint64 price_raw, bool buy) {
  if (symbol.isEmpty()) return;
  markers_[symbol].push_back(Marker{ts, price_raw, buy});
  if (symbol == symbol_) update();
}

void CandleChart::clear_markers() {
  markers_.clear();
  update();
}

void CandleChart::paintEvent(QPaintEvent* event) {
  (void)event;
  QPainter p(this);
  p.setRenderHint(QPainter::Antialiasing, true);
  p.fillRect(rect(), QColor(0x12, 0x15, 0x1b));

  const QRectF area = rect().adjusted(10, 10, -kRightAxis, -10);
  if (area.width() <= 10 || area.height() <= 10) return;

  p.setPen(QColor(0x6b, 0x76, 0x88));
  p.setFont(font());
  p.drawText(QRectF(14, 8, 320, 20), Qt::AlignLeft | Qt::AlignVCenter,
             QString("%1 · 1 分钟真实 K 线").arg(symbol_.isEmpty() ? "-" : symbol_));

  const QVector<BarEvent> all = bars_.value(symbol_);
  if (all.isEmpty()) {
    p.setPen(QColor(0x8b, 0x94, 0xa6));
    p.drawText(rect(), Qt::AlignCenter, "等待真实行情封口 1 分钟 Bar（预热中）\n不合成示例数据");
    return;
  }

  const int n = std::min<int>(static_cast<int>(all.size()), kMaxBars);
  const QVector<BarEvent> bars = all.mid(all.size() - n);

  qint64 min_raw = bars[0].low_raw;
  qint64 max_raw = bars[0].high_raw;
  qint64 max_vol = 1;
  for (const auto& b : bars) {
    min_raw = std::min(min_raw, b.low_raw);
    max_raw = std::max(max_raw, b.high_raw);
    max_vol = std::max(max_vol, b.volume_lots);
  }
  double lo = static_cast<double>(min_raw);
  double hi = static_cast<double>(max_raw);
  if (hi <= lo) {
    hi = lo + 1.0;
    lo -= 1.0;
  }
  const double pad = (hi - lo) * 0.06;
  lo -= pad;
  hi += pad;

  const double volume_h = area.height() * 0.18;
  const double price_top = area.top();
  const double price_h = area.height() - volume_h - 8;
  const double step = area.width() / static_cast<double>(n);
  const double body_w = std::min(24.0, std::max(1.0, step * 0.68));

  auto x_of = [&](int i) { return area.left() + step * (static_cast<double>(i) + 0.5); };
  auto y_of = [&](double v) {
    return price_top + (hi - v) / (hi - lo) * price_h;
  };

  // 网格与右侧价格刻度
  p.setPen(QPen(QColor(0x22, 0x27, 0x31), 1));
  for (int i = 0; i <= 4; ++i) {
    const double y = price_top + price_h * static_cast<double>(i) / 4.0;
    p.drawLine(QPointF(area.left(), y), QPointF(area.right(), y));
    const double v = hi - (hi - lo) * static_cast<double>(i) / 4.0;
    const qint64 raw = static_cast<qint64>(std::llround(v));
    p.setPen(QColor(0x8b, 0x94, 0xa6));
    p.drawText(QRectF(area.right() + 6, y - 8, kRightAxis - 8, 16),
               Qt::AlignLeft | Qt::AlignVCenter, fmt_price(raw));
    p.setPen(QPen(QColor(0x22, 0x27, 0x31), 1));
  }

  // K 线与成交量
  for (int i = 0; i < n; ++i) {
    const auto& b = bars[i];
    const double x = x_of(i);
    const bool up = b.close_raw >= b.open_raw;
    const QColor color = up ? up_color() : down_color();
    p.setPen(QPen(color, 1));
    p.drawLine(QPointF(x, y_of(static_cast<double>(b.high_raw))),
               QPointF(x, y_of(static_cast<double>(b.low_raw))));

    const double y_open = y_of(static_cast<double>(b.open_raw));
    const double y_close = y_of(static_cast<double>(b.close_raw));
    const double top = std::min(y_open, y_close);
    const double h = std::max(1.0, std::abs(y_close - y_open));
    p.fillRect(QRectF(x - body_w / 2.0, top, body_w, h), color);

    const double vh = static_cast<double>(b.volume_lots) / static_cast<double>(max_vol) * volume_h;
    p.fillRect(QRectF(x - body_w / 2.0, area.bottom() - vh, body_w, vh),
               QColor(color.red(), color.green(), color.blue(), 140));
  }

  // 均线：MA5 / MA20，直接由收盘价计算（仅绘制用途）。
  const int windows[2] = {5, 20};
  const QColor ma_colors[2] = {QColor(0xf5, 0xc2, 0x42), QColor(0x6c, 0xa8, 0xff)};
  for (int w = 0; w < 2; ++w) {
    QPainterPath path;
    bool started = false;
    double sum = 0.0;
    for (int i = 0; i < n; ++i) {
      sum += static_cast<double>(bars[i].close_raw);
      if (i >= windows[w]) sum -= static_cast<double>(bars[i - windows[w]].close_raw);
      if (i + 1 < windows[w]) continue;
      const double avg = sum / static_cast<double>(windows[w]);
      const QPointF pt(x_of(i), y_of(avg));
      if (!started) {
        path.moveTo(pt);
        started = true;
      } else {
        path.lineTo(pt);
      }
    }
    p.setPen(QPen(ma_colors[w], 1.2));
    p.drawPath(path);
  }

  // 虚拟成交标记：B 买 / S 卖
  const QVector<Marker> markers = markers_.value(symbol_);
  QFont small = font();
  small.setPointSizeF(std::max(7.0, small.pointSizeF() - 1.0));
  p.setFont(small);
  const qint64 first_ts = bars.front().ts;
  for (const auto& m : markers) {
    if (m.ts < first_ts) continue;
    // 找到标记时间所属/最近的 Bar 位置
    int idx = n - 1;
    for (int i = 0; i < n; ++i) {
      if (bars[i].ts >= m.ts) {
        idx = i;
        break;
      }
    }
    const double x = x_of(idx);
    const double y = y_of(static_cast<double>(m.price_raw));
    const QColor c = m.buy ? up_color() : down_color();
    p.setPen(QPen(c, 1.5));
    p.setBrush(c);
    QPainterPath tri;
    if (m.buy) {
      tri.moveTo(x, y + 10);
      tri.lineTo(x - 5, y + 19);
      tri.lineTo(x + 5, y + 19);
    } else {
      tri.moveTo(x, y - 10);
      tri.lineTo(x - 5, y - 19);
      tri.lineTo(x + 5, y - 19);
    }
    tri.closeSubpath();
    p.drawPath(tri);
    p.drawText(QRectF(x - 8, m.buy ? y + 19 : y - 34, 16, 14), Qt::AlignCenter,
               m.buy ? "B" : "S");
  }
  p.setBrush(Qt::NoBrush);
}
