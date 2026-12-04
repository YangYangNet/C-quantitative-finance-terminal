#include "candle_widget.hpp"

#include "chart_math.hpp"

#include <qft/indicators/moving_average.hpp>

#include <QBrush>
#include <QColor>
#include <QDateTime>
#include <QFontMetrics>
#include <QMouseEvent>
#include <QPainter>
#include <QPen>
#include <QRectF>
#include <QWheelEvent>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <iterator>
#include <string>
#include <utility>

namespace {

constexpr int kMarginLeft = 12;
constexpr int kMarginRight = 76;
constexpr int kMarginTop = 28;
constexpr int kMarginBottom = 56;
constexpr std::size_t kMinVisible = 20;
constexpr std::size_t kMaxVisible = 1000;
constexpr std::size_t kMaShort = 5;
constexpr std::size_t kMaMedium = 10;
constexpr std::size_t kMaLong = 20;

const QColor kBackground(18, 20, 26);
const QColor kGrid(42, 48, 60);
const QColor kText(176, 186, 202);
const QColor kCrosshair(196, 204, 218);
const QColor kTooltipText(226, 232, 240);
const QColor kMa5Color(243, 196, 94);
const QColor kMa10Color(126, 176, 246);
const QColor kMa20Color(203, 138, 226);
const QColor kUpColor(239, 75, 75);
const QColor kDownColor(46, 199, 111);

QString fixed_price(double raw) {
  return QString::number(raw / 100000000.0, 'f', 2);
}

QString bar_time(const qft::storage::BarRow& bar) {
  return QDateTime::fromMSecsSinceEpoch(bar.ts / 1000000)
      .toString(QStringLiteral("yyyy-MM-dd HH:mm"));
}

}  // namespace

CandleWidget::CandleWidget(QWidget* parent) : QWidget(parent) {
  setMouseTracking(true);
  setCursor(Qt::CrossCursor);
  setAttribute(Qt::WA_OpaquePaintEvent, true);
  setAutoFillBackground(false);
}

void CandleWidget::setEarlierBarsCallback(EarlierBarsCallback callback) {
  earlier_callback_ = std::move(callback);
}

void CandleWidget::setBars(std::vector<qft::storage::BarRow> bars) {
  bars_ = std::move(bars);
  recomputeIndicators();
  earlier_requested_ = false;
  visible_count_ = qft::chart::clamp_visible(visible_count_, bars_.size(), kMinVisible, kMaxVisible);
  first_ = bars_.empty() ? 0 : bars_.size() - visible_count_;
  clampView();
  update();
}

void CandleWidget::prependBars(std::vector<qft::storage::BarRow> older) {
  if (older.empty()) return;
  const std::size_t added = older.size();
  const std::size_t old_first = first_;
  bars_.insert(bars_.begin(), std::make_move_iterator(older.begin()),
               std::make_move_iterator(older.end()));
  recomputeIndicators();
  earlier_requested_ = false;
  visible_count_ = qft::chart::clamp_visible(visible_count_, bars_.size(), kMinVisible, kMaxVisible);
  first_ = std::min(old_first + added, bars_.size() - visible_count_);
  update();
}

void CandleWidget::setLoading(bool loading) noexcept {
  if (loading_ == loading) return;
  loading_ = loading;
  update();
}

void CandleWidget::recomputeIndicators() {
  std::vector<std::int64_t> closes;
  closes.reserve(bars_.size());
  for (const auto& bar : bars_) closes.push_back(bar.close);
  ma5_ = qft::indicators::sma(closes, kMaShort);
  ma10_ = qft::indicators::sma(closes, kMaMedium);
  ma20_ = qft::indicators::sma(closes, kMaLong);
}

void CandleWidget::requestEarlierIfNeeded(bool hitting_left) {
  if (!hitting_left || bars_.empty() || loading_ || earlier_requested_ || !earlier_callback_) {
    return;
  }
  if (bars_.size() < static_cast<std::size_t>(kMaxVisible)) return;  // 首屏没装满，说明没有更早数据
  earlier_requested_ = true;
  earlier_callback_(bars_.front().ts);
}

CandleWidget::PlotBox CandleWidget::plotBox() const noexcept {
  const int w = width();
  const int h = height();
  PlotBox box;
  box.left = kMarginLeft;
  box.top = kMarginTop;
  box.width = std::max(1, w - kMarginLeft - kMarginRight);
  const int body_height = std::max(60, h - kMarginTop - kMarginBottom);
  box.price_height = std::max(30, static_cast<int>(body_height * 0.72));
  box.volume_top = box.top + box.price_height + 18;
  box.volume_height = std::max(20, box.top + body_height - box.volume_top);
  return box;
}

double CandleWidget::barWidth() const noexcept {
  return plotBox().width / static_cast<double>(std::max<std::size_t>(1, visible_count_));
}

void CandleWidget::clampView() noexcept {
  visible_count_ = qft::chart::clamp_visible(visible_count_, bars_.size(), kMinVisible, kMaxVisible);
  if (bars_.empty()) {
    first_ = 0;
    return;
  }
  first_ = std::min(first_, bars_.size() - visible_count_);
}

void CandleWidget::paintEvent(QPaintEvent*) {
  QPainter painter(this);
  painter.setRenderHint(QPainter::Antialiasing, false);
  painter.fillRect(rect(), kBackground);
  if (bars_.empty()) {
    drawEmptyState(painter);
    drawLoadingState(painter);
    return;
  }

  const auto box = plotBox();
  const std::size_t end = std::min(first_ + visible_count_, bars_.size());
  double min_price = bars_[first_].low;
  double max_price = bars_[first_].high;
  double max_volume = 0.0;
  for (std::size_t i = first_; i < end; ++i) {
    min_price = std::min(min_price, static_cast<double>(bars_[i].low));
    max_price = std::max(max_price, static_cast<double>(bars_[i].high));
    max_volume = std::max(max_volume, static_cast<double>(bars_[i].volume));
    // MA 用的是窗口外的收盘价，可能落在当前可见区间之外，一起纳入范围避免画线漂移出去。
    for (const MaSeries* series : {&ma5_, &ma10_, &ma20_}) {
      if (i < series->size() && (*series)[i].has_value()) {
        min_price = std::min(min_price, *(*series)[i]);
        max_price = std::max(max_price, *(*series)[i]);
      }
    }
  }
  const double pad = std::max(1.0, (max_price - min_price) * 0.04);
  min_price -= pad;
  max_price += pad;
  if (max_volume <= 0) max_volume = 1;

  drawGrid(painter, box, min_price, max_price, max_volume);
  drawCandles(painter, box, min_price, max_price, max_volume);
  drawCrosshair(painter, box);
  drawLoadingState(painter);
}

void CandleWidget::drawEmptyState(QPainter& painter) const {
  painter.setPen(kText);
  painter.drawText(rect(), Qt::AlignCenter,
                   QStringLiteral("数据湖里还没有 K 线\n请先 qft-cli import csv ..."));
}

void CandleWidget::drawLoadingState(QPainter& painter) const {
  if (!loading_) return;
  const QRect badge(width() / 2 - 54, 6, 108, 20);
  painter.setPen(Qt::NoPen);
  painter.setBrush(QColor(30, 34, 43, 235));
  painter.drawRect(badge);
  painter.setPen(kTooltipText);
  painter.drawText(badge, Qt::AlignCenter, QStringLiteral("加载中…"));
}

void CandleWidget::drawGrid(QPainter& painter, const PlotBox& box, double min_price,
                            double max_price, double max_volume) const {
  QPen pen(kGrid);
  pen.setWidth(1);

  for (int i = 0; i <= 4; ++i) {
    const double ratio = i / 4.0;
    const int y = box.top + static_cast<int>(ratio * box.price_height);
    painter.setPen(pen);
    painter.drawLine(box.left, y, box.left + box.width, y);
    const double price = max_price - ratio * (max_price - min_price);
    // 刻度文字必须用浅色画笔；沿用网格的深灰等于没画。
    painter.setPen(kText);
    painter.drawText(QRectF(box.left + box.width + 6, y - 9, kMarginRight - 10, 18),
                     Qt::AlignLeft | Qt::AlignVCenter, fixed_price(price));
  }

  const int volume_y = box.volume_top + box.volume_height;
  painter.setPen(pen);
  painter.drawLine(box.left, volume_y, box.left + box.width, volume_y);
  painter.setPen(kText);
  painter.drawText(QRectF(box.left + 4, box.volume_top - 16, 160, 16), Qt::AlignLeft,
                   QStringLiteral("VOL"));
  painter.drawText(QRectF(box.left + box.width + 6, box.volume_top - 4, kMarginRight - 10, 18),
                   Qt::AlignLeft, QString::number(max_volume / 100000000.0, 'f', 0));

  for (int i = 0; i <= 4; ++i) {
    const double ratio = i / 4.0;
    const int x = box.left + static_cast<int>(ratio * box.width);
    painter.setPen(pen);
    painter.drawLine(x, box.top, x, volume_y);
    const std::size_t index = std::min(first_ + static_cast<std::size_t>(ratio * visible_count_),
                                       bars_.size() - 1);
    painter.setPen(kText);
    painter.drawText(QRectF(x - 44, volume_y + 4, 88, 18), Qt::AlignHCenter,
                     QDateTime::fromMSecsSinceEpoch(bars_[index].ts / 1000000)
                         .toString(QStringLiteral("MM-dd HH:mm")));
  }
}

void CandleWidget::drawCandles(QPainter& painter, const PlotBox& box, double min_price,
                               double max_price, double max_volume) const {
  const std::size_t end = std::min(first_ + visible_count_, bars_.size());
  const double step = barWidth();
  const double body_width = std::max(1.0, step * 0.68);
  const double price_scale = box.price_height / (max_price - min_price);
  const int volume_y = box.volume_top + box.volume_height;
  const auto y_price = [&](double price) {
    return box.top + static_cast<int>((max_price - price) * price_scale);
  };
  const auto x_of = [&](std::size_t i) {
    return box.left + (static_cast<double>(i - first_) + 0.5) * step;
  };

  for (std::size_t i = first_; i < end; ++i) {
    const auto& bar = bars_[i];
    const bool up = bar.close >= bar.open;
    const QColor color = up ? kUpColor : kDownColor;
    const double x = x_of(i);
    painter.setPen(QPen(color, 1));
    painter.drawLine(static_cast<int>(x), y_price(bar.high), static_cast<int>(x), y_price(bar.low));

    const int y_open = y_price(bar.open);
    const int y_close = y_price(bar.close);
    const QRectF body(x - body_width / 2.0, std::min(y_open, y_close), body_width,
                      std::max(1, std::abs(y_close - y_open)));
    painter.setBrush(QBrush(up ? color : QColor(color.red(), color.green(), color.blue(), 190)));
    painter.drawRect(body);

    const int vol_height = static_cast<int>(bar.volume / max_volume * box.volume_height);
    painter.fillRect(QRectF(x - body_width / 2.0, volume_y - std::max(1, vol_height), body_width,
                            std::max(1, vol_height)),
                     QColor(color.red(), color.green(), color.blue(), 150));
  }
  painter.setBrush(Qt::NoBrush);

  const std::array<std::size_t, 3> periods{kMaShort, kMaMedium, kMaLong};
  const std::array<std::pair<const MaSeries*, QColor>, 3> mas{{
      {&ma5_, kMa5Color}, {&ma10_, kMa10Color}, {&ma20_, kMa20Color},
  }};
  int legend_x = box.left + 6;
  for (std::size_t m = 0; m < mas.size(); ++m) {
    const auto& series = *mas[m].first;
    painter.setPen(QPen(mas[m].second, 1));
    for (std::size_t i = std::max<std::size_t>(first_, 1); i < end; ++i) {
      if (!series[i] || !series[i - 1]) continue;
      painter.drawLine(static_cast<int>(x_of(i - 1)), y_price(*series[i - 1]),
                       static_cast<int>(x_of(i)), y_price(*series[i]));
    }
    const std::size_t last = end == 0 ? 0 : end - 1;
    const QString value = last < series.size() && series[last]
                              ? fixed_price(*series[last])
                              : QStringLiteral("--");
    painter.drawText(QRectF(legend_x, box.top - 20, 108, 16), Qt::AlignLeft,
                     QStringLiteral("MA%1 %2").arg(periods[m]).arg(value));
    legend_x += 112;
  }
}

void CandleWidget::drawCrosshair(QPainter& painter, const PlotBox& box) const {
  if (mouse_x_ < box.left || mouse_x_ > box.left + box.width || mouse_y_ < box.top ||
      mouse_y_ > box.volume_top + box.volume_height) {
    return;
  }
  const double step = barWidth();
  const auto offset = static_cast<std::size_t>(
      std::max(0.0, std::floor((mouse_x_ - box.left) / step)));
  const std::size_t index = std::min(first_ + offset, bars_.size() - 1);
  const int x = box.left + static_cast<int>((static_cast<double>(index - first_) + 0.5) * step);
  const auto& bar = bars_[index];

  QPen cross(kCrosshair);
  cross.setStyle(Qt::DashLine);
  painter.setPen(cross);
  painter.drawLine(x, box.top, x, box.volume_top + box.volume_height);
  if (mouse_y_ <= box.top + box.price_height) {
    painter.drawLine(box.left, mouse_y_, box.left + box.width, mouse_y_);
  }

  const QString price = QStringLiteral("O %1  H %2  L %3  C %4")
                            .arg(fixed_price(bar.open), fixed_price(bar.high),
                                 fixed_price(bar.low), fixed_price(bar.close));
  const QString volume = QStringLiteral("V %1").arg(
      QString::number(bar.volume / 100000000.0, 'f', 2));
  const std::array<QString, 3> lines = {bar_time(bar), price, volume};
  QFontMetrics metrics(font());
  int box_width = 0;
  for (const auto& line : lines) box_width = std::max(box_width, metrics.horizontalAdvance(line));
  box_width += 20;
  const int box_height = metrics.height() * 3 + 14;
  const int px = std::min(mouse_x_ + 14, box.left + box.width - box_width);
  const int py = std::max(box.top, mouse_y_ - box_height - 12);
  painter.setPen(Qt::NoPen);
  painter.setBrush(QColor(30, 34, 43, 235));
  painter.drawRect(QRect(px, py, box_width, box_height));
  painter.setPen(kTooltipText);
  for (int i = 0; i < 3; ++i) {
    painter.drawText(px + 10, py + 6 + (i + 1) * metrics.height(), lines[i]);
  }
}

void CandleWidget::wheelEvent(QWheelEvent* event) {
  if (bars_.empty()) return;
  const auto box = plotBox();
  const double ratio =
      box.width > 0 ? std::clamp((event->position().x() - box.left) / box.width, 0.0, 1.0) : 0.5;
  const double factor = event->angleDelta().y() > 0 ? 1.0 / 1.25 : 1.25;
  const auto window = qft::chart::zoom_window(first_, visible_count_, ratio, factor, bars_.size(),
                                              kMinVisible, kMaxVisible);
  if (window.count == 0) return;
  first_ = window.first;
  visible_count_ = window.count;
  if (factor > 1.0 && first_ == 0) requestEarlierIfNeeded(true);
  mouse_x_ = static_cast<int>(event->position().x());
  mouse_y_ = static_cast<int>(event->position().y());
  update();
  event->accept();
}

void CandleWidget::mousePressEvent(QMouseEvent* event) {
  if (event->button() != Qt::LeftButton || bars_.empty()) return;
  panning_ = true;
  pan_start_x_ = static_cast<int>(event->position().x());
  pan_start_first_ = first_;
  setCursor(Qt::ClosedHandCursor);
  event->accept();
}

void CandleWidget::mouseMoveEvent(QMouseEvent* event) {
  mouse_x_ = static_cast<int>(event->position().x());
  mouse_y_ = static_cast<int>(event->position().y());
  if (panning_ && !bars_.empty()) {
    const std::int64_t shift =
        std::lround((pan_start_x_ - static_cast<double>(mouse_x_)) / barWidth());
    const auto new_first = qft::chart::pan_first(pan_start_first_, shift, visible_count_,
                                                 bars_.size());
    if (shift > 0 && new_first == 0) requestEarlierIfNeeded(true);
    first_ = new_first;
  }
  update();
  event->accept();
}

void CandleWidget::mouseReleaseEvent(QMouseEvent* event) {
  if (panning_) {
    panning_ = false;
    setCursor(Qt::CrossCursor);
  }
  event->accept();
}

void CandleWidget::leaveEvent(QEvent*) {
  if (!panning_) {
    mouse_x_ = -1;
    mouse_y_ = -1;
    update();
  }
}

void CandleWidget::resizeEvent(QResizeEvent*) { clampView(); }
