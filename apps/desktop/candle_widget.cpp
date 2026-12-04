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
constexpr std::size_t kDefaultVisible = 240;
constexpr std::size_t kMinVisible = 20;
// 缩放/翻页后可视上限。LOD 金字塔保证绘制复杂度与像素数同阶，
// 所以这里放开到百万级：拖到底不会"顶住"，缩小能看到全部已加载数据。
constexpr std::size_t kMaxVisible = 1000000;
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

// 时间轴刻度按可见跨度自适应：intraday 只显示时分秒，跨月显示日期。
QString axis_time(qft::storage::TimestampNs ts, qft::storage::TimestampNs span_ns) {
  const auto dt = QDateTime::fromMSecsSinceEpoch(ts / 1000000);
  constexpr qft::storage::TimestampNs kDay = 86400LL * 1000000000LL;
  if (span_ns < kDay) return dt.toString(QStringLiteral("HH:mm:ss"));
  if (span_ns < 30 * kDay) return dt.toString(QStringLiteral("MM-dd HH:mm"));
  if (span_ns < 365 * kDay) return dt.toString(QStringLiteral("MM-dd"));
  return dt.toString(QStringLiteral("yyyy-MM"));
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
  // 首屏固定默认档位（不足 240 根取实际根数），不沿用 resize 阶段被钳成的 0。
  visible_count_ = qft::chart::initial_visible(bars_.size(), kDefaultVisible, kMinVisible,
                                               kMaxVisible);
  first_ = bars_.empty() ? 0 : bars_.size() - visible_count_;
  rebuildLod();
  update();
}

void CandleWidget::rebuildLod() {
  lod_levels_.clear();
  if (bars_.size() < 2) return;
  // 桶宽 2,4,8,...；100 万根时最粗一层只需约 244 桶，绘制与像素数同阶。
  std::size_t source_step = 1;
  for (std::size_t step = 2; step <= 4096 && step <= bars_.size(); step <<= 1) {
    const LodLevel* source = source_step == 1 ? nullptr : &lod_levels_.back();
    const std::size_t src_step = source_step;
    const auto at = [&](std::size_t index) -> LodBar {
      if (source == nullptr) {
        const auto& bar = bars_[index];
        return {bar.ts, bar.close_ts, bar.open, bar.high, bar.low, bar.close, bar.volume};
      }
      return (*source)[index / src_step];
    };
    LodLevel level;
    level.reserve(bars_.size() / step + 1);
    for (std::size_t begin = 0; begin < bars_.size(); begin += step) {
      const std::size_t end = std::min(begin + step, bars_.size());
      LodBar merged = at(begin);
      const LodBar last = at(end - 1);
      merged.close = last.close;
      merged.close_ts = last.close_ts;
      for (std::size_t i = begin + 1; i < end; ++i) {
        const LodBar bar = at(i);
        merged.high = std::max(merged.high, bar.high);
        merged.low = std::min(merged.low, bar.low);
        merged.volume += bar.volume;
      }
      level.push_back(merged);
    }
    lod_levels_.push_back(std::move(level));
    source_step = step;
  }
}

CandleWidget::LodBar CandleWidget::lodBar(std::size_t raw_index, std::size_t step) const noexcept {
  if (step <= 1 || raw_index >= bars_.size()) {
    const auto& bar = bars_[std::min(raw_index, bars_.size() - 1)];
    return {bar.ts, bar.close_ts, bar.open, bar.high, bar.low, bar.close, bar.volume};
  }
  const std::size_t level = qft::chart::lod_level_index(step);
  const auto& bucket = lod_levels_[std::min(level, lod_levels_.size() - 1)];
  return bucket[std::min(raw_index / step, bucket.size() - 1)];
}

void CandleWidget::prependBars(std::vector<qft::storage::BarRow> older) {
  if (older.empty()) return;
  const std::size_t added = older.size();
  const std::size_t old_first = first_;
  bars_.insert(bars_.begin(), std::make_move_iterator(older.begin()),
               std::make_move_iterator(older.end()));
  recomputeIndicators();
  rebuildLod();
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
  // 视窗上限已经是百万级，翻页阈值必须独立：首屏只取了一页时也要能继续向前。
  if (bars_.size() < paging_threshold_) return;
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
  // 窗口 show() 时 resizeEvent 早于数据到达。此时不能钳 visible_count_：
  // clamp_visible(240, 0, ...) 会返回 0，数据到达后仍只剩 20 根可见。
  if (bars_.empty()) return;
  visible_count_ = qft::chart::clamp_visible(visible_count_, bars_.size(), kMinVisible, kMaxVisible);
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
  const std::size_t step = qft::chart::lod_bucket_step(
      visible_count_, std::max<std::size_t>(2, static_cast<std::size_t>(box.width)));
  const std::size_t bucket_first = first_ / step;
  const std::size_t bucket_end = (end + step - 1) / step;
  const LodBar first_bucket = lodBar(bucket_first * step, step);
  double min_price = first_bucket.low;
  double max_price = first_bucket.high;
  double max_volume = 0.0;
  for (std::size_t bucket = bucket_first; bucket < bucket_end; ++bucket) {
    const LodBar bar = lodBar(bucket * step, step);
    min_price = std::min(min_price, static_cast<double>(bar.low));
    max_price = std::max(max_price, static_cast<double>(bar.high));
    max_volume = std::max(max_volume, static_cast<double>(bar.volume));
    // MA 用的是窗口外的收盘价，可能落在当前可见区间之外，一起纳入范围避免画线漂移出去。
    const std::size_t sample = std::min(end - 1, (bucket + 1) * step - 1);
    for (const MaSeries* series : {&ma5_, &ma10_, &ma20_}) {
      if (sample < series->size() && (*series)[sample].has_value()) {
        min_price = std::min(min_price, *(*series)[sample]);
        max_price = std::max(max_price, *(*series)[sample]);
      }
    }
  }
  const double pad = std::max(1.0, (max_price - min_price) * 0.04);
  min_price -= pad;
  max_price += pad;
  if (max_volume <= 0) max_volume = 1;

  drawGrid(painter, box, min_price, max_price, max_volume);
  drawCandles(painter, box, min_price, max_price, max_volume, step);
  drawCrosshair(painter, box, min_price, max_price);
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

  const qft::storage::TimestampNs span_ns =
      bars_[std::min(first_ + visible_count_, bars_.size() - 1)].ts - bars_[first_].ts;
  for (int i = 0; i <= 4; ++i) {
    const double ratio = i / 4.0;
    const int x = box.left + static_cast<int>(ratio * box.width);
    painter.setPen(pen);
    painter.drawLine(x, box.top, x, volume_y);
    const std::size_t index = std::min(first_ + static_cast<std::size_t>(ratio * visible_count_),
                                       bars_.size() - 1);
    painter.setPen(kText);
    painter.drawText(QRectF(x - 52, volume_y + 4, 104, 18), Qt::AlignHCenter,
                     axis_time(bars_[index].ts, span_ns));
  }
}

void CandleWidget::drawCandles(QPainter& painter, const PlotBox& box, double min_price,
                               double max_price, double max_volume, std::size_t bucket_step) const {
  const std::size_t end = std::min(first_ + visible_count_, bars_.size());
  const std::size_t bucket_first = first_ / bucket_step;
  const std::size_t bucket_end = (end + bucket_step - 1) / bucket_step;
  const double pixel_per_bar = barWidth();
  const double body_width = std::max(1.0, pixel_per_bar * static_cast<double>(bucket_step) * 0.68);
  const double price_scale = box.price_height / (max_price - min_price);
  const int volume_y = box.volume_top + box.volume_height;
  const auto y_price = [&](double price) {
    return box.top + static_cast<int>((max_price - price) * price_scale);
  };
  // 桶中心的原始下标决定横坐标；缩放/平移后 LOD 桶与原始时间轴仍然对齐。
  const auto x_of_bucket = [&](std::size_t bucket) {
    const double center = (static_cast<double>(bucket) + 0.5) * static_cast<double>(bucket_step);
    return box.left + (center - static_cast<double>(first_) + 0.5) * pixel_per_bar;
  };

  for (std::size_t bucket = bucket_first; bucket < bucket_end; ++bucket) {
    const LodBar bar = lodBar(bucket * bucket_step, bucket_step);
    const bool up = bar.close >= bar.open;
    const QColor color = up ? kUpColor : kDownColor;
    const double x = x_of_bucket(bucket);
    painter.setPen(QPen(color, 1));
    painter.drawLine(static_cast<int>(x), y_price(bar.high), static_cast<int>(x), y_price(bar.low));

    const int y_open = y_price(static_cast<double>(bar.open));
    const int y_close = y_price(static_cast<double>(bar.close));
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
    // 每个桶画一个 MA 采样点，而不是逐根原始 bar：缩到百万根也只画几百段线。
    bool has_previous = false;
    double previous_x = 0;
    double previous_y = 0;
    for (std::size_t bucket = bucket_first; bucket < bucket_end; ++bucket) {
      const std::size_t sample = std::min(end - 1, (bucket + 1) * bucket_step - 1);
      if (sample >= series.size() || !series[sample]) continue;
      const double x = x_of_bucket(bucket);
      const double y = y_price(*series[sample]);
      if (has_previous) painter.drawLine(static_cast<int>(previous_x), static_cast<int>(previous_y),
                                         static_cast<int>(x), static_cast<int>(y));
      previous_x = x;
      previous_y = y;
      has_previous = true;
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

void CandleWidget::drawCrosshair(QPainter& painter, const PlotBox& box, double min_price,
                                 double max_price) const {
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

  // 价格/时间轴标签：十字光标在哪个轴上，就在该轴画高亮标签。
  if (mouse_y_ <= box.top + box.price_height) {
    const double ratio =
        (mouse_y_ - box.top) / static_cast<double>(std::max(1, box.price_height));
    const double hover_price = max_price - ratio * (max_price - min_price);
    const QRect label(box.left + box.width + 2, mouse_y_ - 10, kMarginRight - 6, 20);
    painter.setPen(Qt::NoPen);
    painter.setBrush(QColor(58, 66, 82, 245));
    painter.drawRect(label);
    painter.setPen(Qt::white);
    painter.drawText(label, Qt::AlignCenter, fixed_price(hover_price));
  }
  const int axis_y = box.volume_top + box.volume_height + 24;
  const QRect time_label(x - 52, axis_y, 104, 18);
  painter.setPen(Qt::NoPen);
  painter.setBrush(QColor(58, 66, 82, 245));
  painter.drawRect(time_label);
  painter.setPen(Qt::white);
  painter.drawText(time_label, Qt::AlignCenter, bar_time(bar));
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
