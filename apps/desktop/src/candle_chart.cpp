#include "candle_chart.hpp"

#include <QDateTime>
#include <QFontMetrics>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPaintEvent>
#include <QPen>
#include <QTimeZone>
#include <QWheelEvent>

#include <algorithm>
#include <cmath>

#include "qft/core/decimal.hpp"
#include "qft/core/types.hpp"

namespace {

constexpr int kRightAxis = 68;
constexpr int kMaxBarsStored = 20000;

qint64 tf_ns(const QString& tf) {
  if (tf == "m5") return 5 * 60'000'000'000LL;
  if (tf == "m15") return 15 * 60'000'000'000LL;
  if (tf == "h1") return 60 * 60'000'000'000LL;
  if (tf == "d1") return 24 * 3600'000'000'000LL;
  return 60'000'000'000LL;
}

QString fmt_price(qint64 raw) {
  return QString::fromStdString(qft::core::price_from_raw(raw).v.to_string(2));
}

QString fmt_ts_short(qint64 ts_ns, const QString& tf) {
  const qint64 secs = ts_ns / 1'000'000'000LL;
  auto dt = QDateTime::fromSecsSinceEpoch(secs, QTimeZone::UTC).addSecs(8 * 3600);
  if (tf == "d1") return dt.toString("yyyy-MM-dd");
  if (tf == "h1" || tf == "m15" || tf == "m5") return dt.toString("MM-dd HH:mm");
  return dt.toString("HH:mm");
}

}  // namespace

CandleChart::CandleChart(QWidget* parent) : QWidget(parent) {
  setMinimumSize(480, 280);
  setAutoFillBackground(false);
  setMouseTracking(true);
  setFocusPolicy(Qt::StrongFocus);
  fps_timer_.start();
}

qint64 CandleChart::timeframe_ns() const { return tf_ns(timeframe_); }

void CandleChart::set_symbol(const QString& symbol) {
  symbol_ = symbol;
  pan_offset_ = 0;
  update();
}

void CandleChart::set_history(const QString& symbol, const QVector<BarEvent>& bars) {
  if (symbol.isEmpty()) return;
  QVector<BarEvent> sorted = bars;
  std::stable_sort(sorted.begin(), sorted.end(),
                   [](const BarEvent& a, const BarEvent& b) { return a.ts < b.ts; });
  QVector<BarEvent> deduped;
  deduped.reserve(sorted.size());
  for (const auto& b : sorted) {
    if (!deduped.isEmpty() && deduped.back().ts == b.ts) {
      deduped.back() = b;
    } else {
      deduped.push_back(b);
    }
  }
  if (deduped.size() > kMaxBarsStored) {
    deduped = deduped.mid(deduped.size() - kMaxBarsStored);
  }
  bars_.insert(symbol, deduped);
  if (symbol == symbol_) {
    pan_offset_ = 0;
    update();
  }
}

void CandleChart::add_bar(const BarEvent& bar) {
  auto& list = bars_[bar.symbol];
  if (!list.isEmpty()) {
    if (bar.ts < list.back().ts) return;  // 旧周期 Bar 不回写，避免覆盖已加载历史
    if (bar.ts == list.back().ts) {       // 同一周期重复到达：以最新封口结果替换
      list.back() = bar;
      if (bar.symbol == symbol_) update();
      return;
    }
  }
  list.push_back(bar);
  if (list.size() > kMaxBarsStored) list.remove(0, list.size() - kMaxBarsStored);
  if (bar.symbol == symbol_) {
    if (pan_offset_ > 0) ++pan_offset_;
    update();
  }
}

void CandleChart::add_marker(const QString& symbol, const QString& decision_id, qint64 ts,
                             qint64 price_raw, bool buy) {
  if (symbol.isEmpty()) return;
  markers_[symbol].push_back(Marker{decision_id, ts, price_raw, buy});
  if (symbol == symbol_) update();
}

void CandleChart::clear_markers() {
  markers_.clear();
  marker_hits_.clear();
  update();
}

void CandleChart::reset_session() {
  bars_.clear();
  markers_.clear();
  marker_hits_.clear();
  pan_offset_ = 0;
  update();
}

void CandleChart::set_timeframe(const QString& timeframe) {
  timeframe_ = timeframe;
  pan_offset_ = 0;
  update();
}

void CandleChart::set_theme(bool dark, const QColor& up, const QColor& down) {
  dark_ = dark;
  up_color_ = up;
  down_color_ = down;
  if (dark) {
    bg_color_ = QColor(0x12, 0x15, 0x1b);
    grid_color_ = QColor(0x22, 0x27, 0x31);
    text_color_ = QColor(0xd7, 0xdc, 0xe5);
    muted_color_ = QColor(0x8b, 0x94, 0xa6);
  } else {
    bg_color_ = QColor(0xff, 0xff, 0xff);
    grid_color_ = QColor(0xe2, 0xe7, 0xef);
    text_color_ = QColor(0x1f, 0x24, 0x30);
    muted_color_ = QColor(0x65, 0x70, 0x85);
  }
  update();
}

void CandleChart::set_adjust(const QString& mode, double factor) {
  adjust_mode_ = mode;
  adjust_factor_ = factor > 0.0 ? factor : 1.0;
  update();
}

void CandleChart::paintEvent(QPaintEvent* event) {
  (void)event;
  ++frames_;
  if (fps_timer_.elapsed() >= 1000) {
    fps_ = static_cast<double>(frames_) * 1000.0 / static_cast<double>(fps_timer_.elapsed());
    frames_ = 0;
    fps_timer_.restart();
  }

  QPainter p(this);
  p.setRenderHint(QPainter::Antialiasing, true);
  p.fillRect(rect(), bg_color_);
  marker_hits_.clear();

  const QRectF area = rect().adjusted(10, 32, -kRightAxis, -10);
  last_area_ = area;
  if (area.width() <= 10 || area.height() <= 10) return;

  const QString tf_label = timeframe_ == "m1" ? "1 分钟"
                           : timeframe_ == "m5" ? "5 分钟"
                           : timeframe_ == "m15" ? "15 分钟"
                           : timeframe_ == "h1" ? "60 分钟"
                                                : "日线";
  p.setPen(muted_color_);
  p.drawText(QRectF(14, 8, width() - 28, 20), Qt::AlignLeft | Qt::AlignVCenter,
             QString("%1 · %2真实 K 线 · %3 · 滚动/缩放 %4 根（滚轮缩放 · 拖动平移 · 十字光标）")
                 .arg(symbol_.isEmpty() ? "-" : symbol_, tf_label, adjust_mode_)
                 .arg(visible_bars_));

  const QVector<BarEvent> all = bars_.value(symbol_);
  if (all.isEmpty()) {
    p.setPen(muted_color_);
    p.drawText(rect(), Qt::AlignCenter, "等待真实行情封口 Bar（预热中）\n不合成示例数据");
    return;
  }

  const int total = static_cast<int>(all.size());
  pan_offset_ = std::clamp(pan_offset_, 0, std::max(0, total - 15));
  visible_bars_ = std::clamp(visible_bars_, 15, std::max(15, std::min(800, total)));
  const int end_idx = total - pan_offset_;
  const int start_idx = std::max(0, end_idx - visible_bars_);
  const int n_raw = end_idx - start_idx;
  if (n_raw <= 0) return;

  QVector<BarEvent> view = all.mid(start_idx, n_raw);
  // LOD：可视根数过多时按桶聚合绘制（真实数据聚合，不造数据）。
  int stride = 1;
  if (n_raw > 420) {
    stride = (n_raw + 299) / 300;
    QVector<BarEvent> reduced;
    reduced.reserve(n_raw / stride + 1);
    for (int i = 0; i < view.size(); i += stride) {
      const int j = std::min(i + stride, static_cast<int>(view.size()));
      BarEvent b = view[i];
      for (int k = i + 1; k < j; ++k) {
        b.high_raw = std::max(b.high_raw, view[k].high_raw);
        b.low_raw = std::min(b.low_raw, view[k].low_raw);
        b.close_raw = view[k].close_raw;
        b.volume_lots += view[k].volume_lots;
        b.quality |= view[k].quality;
        b.ts = view[i].ts;
      }
      reduced.push_back(b);
    }
    view = reduced;
  }

  const double adj = adjust_mode_ == "不复权" ? 1.0 : adjust_factor_;
  auto adjust_raw = [adj](qint64 raw) {
    return static_cast<qint64>(std::llround(static_cast<double>(raw) * adj));
  };

  qint64 min_raw = adjust_raw(view[0].low_raw);
  qint64 max_raw = adjust_raw(view[0].high_raw);
  qint64 max_vol = 1;
  for (const auto& b : view) {
    min_raw = std::min(min_raw, adjust_raw(b.low_raw));
    max_raw = std::max(max_raw, adjust_raw(b.high_raw));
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

  const double volume_h = show_volume_ ? area.height() * 0.18 : 0.0;
  const double price_top = area.top();
  const double price_h = area.height() - volume_h - (show_volume_ ? 8 : 0);
  const int n = static_cast<int>(view.size());
  const double step = area.width() / static_cast<double>(n);
  last_step_ = step;
  const double body_w = std::min(24.0, std::max(1.0, step * 0.68));

  auto x_of = [&](int i) { return area.left() + step * (static_cast<double>(i) + 0.5); };
  auto y_of = [&](double v) { return price_top + (hi - v) / (hi - lo) * price_h; };

  // 网格与右侧价格刻度
  if (show_grid_) {
    p.setPen(QPen(grid_color_, 1));
    for (int i = 0; i <= 4; ++i) {
      const double y = price_top + price_h * static_cast<double>(i) / 4.0;
      p.drawLine(QPointF(area.left(), y), QPointF(area.right(), y));
      const double v = hi - (hi - lo) * static_cast<double>(i) / 4.0;
      p.setPen(muted_color_);
      p.drawText(QRectF(area.right() + 6, y - 8, kRightAxis - 8, 16),
                 Qt::AlignLeft | Qt::AlignVCenter, fmt_price(static_cast<qint64>(std::llround(v))));
      p.setPen(QPen(grid_color_, 1));
    }
  }

  // 缺口标记：相邻 Bar 时间跨度超过 1.5 个周期，或 Bar 带质量标记。
  const qint64 expected = tf_ns(timeframe_) * static_cast<qint64>(stride);
  if (show_gap_) {
    for (int i = 1; i < n; ++i) {
      const bool time_gap = view[i].ts - view[i - 1].ts > (expected * 3) / 2;
      const bool flagged = (view[i].quality & 0x3F) != 0;
      if (!time_gap && !flagged) continue;
      const double gx = area.left() + step * static_cast<double>(i);
      p.setPen(QPen(QColor(0xf5, 0xa5, 0x24, 170), 1, Qt::DashLine));
      p.drawLine(QPointF(gx, price_top), QPointF(gx, area.bottom()));
      p.setPen(QColor(0xf5, 0xa5, 0x24));
      QFont gf = font();
      gf.setPointSizeF(std::max(7.0, gf.pointSizeF() - 1.5));
      p.setFont(gf);
      p.drawText(QRectF(gx + 2, price_top + 2, 26, 14), Qt::AlignLeft | Qt::AlignVCenter, "缺口");
      p.setFont(font());
    }
  }

  // K 线与成交量
  for (int i = 0; i < n; ++i) {
    const auto& b = view[i];
    const double x = x_of(i);
    const qint64 o = adjust_raw(b.open_raw);
    const qint64 h = adjust_raw(b.high_raw);
    const qint64 l = adjust_raw(b.low_raw);
    const qint64 c = adjust_raw(b.close_raw);
    const bool up = c >= o;
    const QColor color = up ? up_color_ : down_color_;
    p.setPen(QPen(color, 1));
    p.drawLine(QPointF(x, y_of(static_cast<double>(h))), QPointF(x, y_of(static_cast<double>(l))));
    const double y_open = y_of(static_cast<double>(o));
    const double y_close = y_of(static_cast<double>(c));
    const double top = std::min(y_open, y_close);
    const double body_h = std::max(1.0, std::abs(y_close - y_open));
    p.fillRect(QRectF(x - body_w / 2.0, top, body_w, body_h), color);

    if (show_volume_) {
      const double vh = static_cast<double>(b.volume_lots) / static_cast<double>(max_vol) * volume_h;
      p.fillRect(QRectF(x - body_w / 2.0, area.bottom() - vh, body_w, vh),
                 QColor(color.red(), color.green(), color.blue(), 140));
    }
  }

  // 均线：只由收盘价计算；遇缺口或质量标记断开，不画假连线。
  if (show_ma_) {
    const int windows[2] = {5, 20};
    const QColor ma_colors[2] = {QColor(0xf5, 0xc2, 0x42), QColor(0x6c, 0xa8, 0xff)};
    for (int w = 0; w < 2; ++w) {
      QPainterPath path;
      bool started = false;
      const int win = std::max(2, windows[w] / std::max(1, stride));
      double sum = 0.0;
      for (int i = 0; i < n; ++i) {
        const double close = static_cast<double>(adjust_raw(view[i].close_raw));
        sum += close;
        if (i >= win) sum -= static_cast<double>(adjust_raw(view[i - win].close_raw));
        if (i + 1 < win) continue;
        const bool gap_before =
            i > 0 && (view[i].ts - view[i - 1].ts > (expected * 3) / 2 ||
                      (view[i].quality & 0x3F) != 0);
        const double avg = sum / static_cast<double>(win);
        const QPointF pt(x_of(i), y_of(avg));
        if (!started || gap_before) {
          path.moveTo(pt);
          started = true;
        } else {
          path.lineTo(pt);
        }
      }
      p.setPen(QPen(ma_colors[w], 1.2));
      p.drawPath(path);
    }
  }

  // 虚拟成交标记：B 买 / S 卖；时间映射到可视区，点击命中返回 decision_id。
  const QVector<Marker> markers = markers_.value(symbol_);
  QFont small = font();
  small.setPointSizeF(std::max(7.0, small.pointSizeF() - 1.0));
  p.setFont(small);
  const qint64 first_ts = view.front().ts;
  const qint64 last_ts = view.back().ts;
  const qint64 span = std::max<qint64>(1, last_ts - first_ts);
  for (const auto& m : markers) {
    if (m.ts < first_ts || m.ts > last_ts + expected * 2) continue;
    const int idx = std::clamp(
        static_cast<int>(std::floor((static_cast<double>(m.ts - first_ts) /
                                     static_cast<double>(span)) *
                                    static_cast<double>(n - 1))),
        0, n - 1);
    const double x = x_of(idx);
    qint64 price = m.price_raw;
    if (price < static_cast<qint64>(lo) || price > static_cast<qint64>(hi)) {
      price = view[idx].close_raw;
    }
    const double y = std::clamp(y_of(static_cast<double>(price)), area.top() + 20, area.bottom() - 20);
    const QColor c = m.buy ? up_color_ : down_color_;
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
    marker_hits_.push_back(
        Hit{QRectF(x - 10, y - 22, 20, 44), m.decision_id});
  }
  p.setBrush(Qt::NoBrush);
  p.setFont(font());

  // 十字光标
  if (crosshair_on_ && last_area_.contains(crosshair_pos_)) {
    const double px = crosshair_pos_.x();
    const double py = crosshair_pos_.y();
    const int idx = std::clamp(static_cast<int>((px - area.left()) / step), 0, n - 1);
    const auto& b = view[idx];
    const double cx = x_of(idx);
    p.setPen(QPen(muted_color_, 1, Qt::DashLine));
    p.drawLine(QPointF(cx, price_top), QPointF(cx, area.bottom()));
    p.drawLine(QPointF(area.left(), py), QPointF(area.right(), py));

    const double price_v = hi - (py - price_top) / price_h * (hi - lo);
    p.fillRect(QRectF(area.right() + 2, py - 9, kRightAxis - 4, 18), grid_color_);
    p.setPen(text_color_);
    p.drawText(QRectF(area.right() + 4, py - 9, kRightAxis - 8, 18),
               Qt::AlignLeft | Qt::AlignVCenter,
               fmt_price(static_cast<qint64>(std::llround(price_v))));

    const qint64 o = adjust_raw(b.open_raw);
    const qint64 c = adjust_raw(b.close_raw);
    const double chg = o > 0 ? (static_cast<double>(c - o) / static_cast<double>(o)) * 100.0 : 0.0;
    const QString info = QString("%1  开 %2  高 %3  低 %4  收 %5  %6%7%  量 %8")
                             .arg(fmt_ts_short(b.ts, timeframe_), fmt_price(o),
                                  fmt_price(adjust_raw(b.high_raw)),
                                  fmt_price(adjust_raw(b.low_raw)), fmt_price(c))
                             .arg(chg >= 0 ? "+" : "")
                             .arg(chg, 0, 'f', 2)
                             .arg(b.volume_lots);
    const QFontMetrics fm(font());
    const int w = std::min(static_cast<int>(area.width()) - 8, fm.horizontalAdvance(info) + 16);
    const QRectF box(area.left() + 6, area.top() + 6, w, 22);
    p.fillRect(box, QColor(dark_ ? 0x1b, 0x20, 0x29 : 0xf7, 0xf9, 0xfc));
    p.setPen(QPen(grid_color_, 1));
    p.drawRect(box);
    p.setPen(text_color_);
    p.drawText(box.adjusted(6, 0, -6, 0), Qt::AlignLeft | Qt::AlignVCenter, info);
  }

  if (fps_ > 0) {
    p.setPen(muted_color_);
    p.drawText(QRectF(area.left(), area.bottom() - 14, 120, 14), Qt::AlignLeft | Qt::AlignVCenter,
               QString("LOD×%1").arg(stride));
  }
}

void CandleChart::wheelEvent(QWheelEvent* event) {
  const int delta = event->angleDelta().y();
  if (delta == 0) return;
  const int total = static_cast<int>(bars_.value(symbol_).size());
  if (total <= 0) return;
  const double factor = delta > 0 ? 0.85 : 1.18;
  visible_bars_ = std::clamp(static_cast<int>(std::llround(visible_bars_ * factor)), 15,
                             std::max(15, std::min(800, total)));
  pan_offset_ = std::clamp(pan_offset_, 0, std::max(0, total - visible_bars_));
  update();
  event->accept();
}

void CandleChart::mousePressEvent(QMouseEvent* event) {
  if (event->button() == Qt::LeftButton) {
    for (const auto& hit : marker_hits_) {
      if (hit.rect.contains(event->position())) {
        emit markerClicked(hit.decision_id);
        return;
      }
    }
    dragging_ = true;
    drag_start_ = event->position();
    drag_start_pan_ = pan_offset_;
  }
}

void CandleChart::mouseMoveEvent(QMouseEvent* event) {
  crosshair_on_ = true;
  crosshair_pos_ = event->position();
  if (dragging_ && last_step_ > 0.0) {
    const double dx = event->position().x() - drag_start_.x();
    const int shift = static_cast<int>(std::llround(dx / last_step_));
    const int total = static_cast<int>(bars_.value(symbol_).size());
    pan_offset_ = std::clamp(drag_start_pan_ - shift, 0, std::max(0, total - visible_bars_));
  }
  update();
}

void CandleChart::mouseReleaseEvent(QMouseEvent* event) {
  (void)event;
  dragging_ = false;
}

void CandleChart::leaveEvent(QEvent* event) {
  (void)event;
  crosshair_on_ = false;
  dragging_ = false;
  update();
}
