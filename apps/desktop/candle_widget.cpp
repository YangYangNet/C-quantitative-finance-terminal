#include "candle_widget.hpp"

#include "chart_math.hpp"

#include <qft/indicators/moving_average.hpp>

#include <QBrush>
#include <QColor>
#include <QDateTime>
#include <QElapsedTimer>
#include <QFontMetrics>
#include <QKeyEvent>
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

CandleWidget::CandleWidget(QWidget* parent) : CandleWidget(darkTheme(), parent) {}

CandleWidget::CandleWidget(const ThemeTokens& tokens, QWidget* parent)
    : QWidget(parent), t_(tokens) {
  setMouseTracking(true);
  setCursor(Qt::CrossCursor);
  setFocusPolicy(Qt::StrongFocus);  // Home/End/0 需要键盘焦点
  setAttribute(Qt::WA_OpaquePaintEvent, true);
  setAutoFillBackground(false);
}

void CandleWidget::setTheme(const ThemeTokens& tokens) {
  t_ = tokens;
  update();
}

void CandleWidget::setEarlierBarsCallback(EarlierBarsCallback callback) {
  earlier_callback_ = std::move(callback);
}

void CandleWidget::setBars(std::vector<qft::storage::BarRow> bars) {
  bars_.assign(std::make_move_iterator(bars.begin()), std::make_move_iterator(bars.end()));
  gaps_.clear();  // 整图替换意味着换了合约/周期，旧缺口不该留在新图上
  recomputeIndicators();
  earlier_requested_ = false;
  // 首屏固定默认档位（不足 240 根取实际根数），不沿用 resize 阶段被钳成的 0。
  visible_count_ = qft::chart::initial_visible(bars_.size(), kDefaultVisible, kMinVisible,
                                               kMaxVisible);
  first_ = bars_.empty() ? 0 : bars_.size() - visible_count_;
  invalidateLod();
  update();
}

void CandleWidget::invalidateLod() noexcept {
  // 前置/替换 bars 后所有桶边界都变了。只标记失效，不重建：下一次 paint
  // 只构建当前 step 真正需要的那一层（按需懒构建），避免每次翻页全量建 12 层。
  for (auto& level : lod_levels_) {
    level.built = false;
    LodLevel{}.bars.swap(level.bars);  // 释放旧层内存，让驻留上限只跟当前档位有关
  }
}

void CandleWidget::ensureLod(std::size_t step) {
  if (bars_.size() < 2 || step <= 1) return;
  step = std::min(step, qft::chart::kMaxLodStep);
  const std::size_t level = qft::chart::lod_level_index(step);
  if (lod_levels_.size() <= level) lod_levels_.resize(level + 1);
  LodLevel& slot = lod_levels_[level];
  if (slot.built) return;
  // 直接从 bars_ 按 step 聚合这一层：不依赖其它层，构建成本 O(bars/step * step)=O(bars)。
  slot.bars.clear();
  slot.bars.reserve(bars_.size() / step + 1);
  for (std::size_t begin = 0; begin < bars_.size(); begin += step) {
    const std::size_t end = std::min(begin + step, bars_.size());
    const auto& first = bars_[begin];
    LodBar merged{first.ts,        first.close_ts, first.open, first.high,
                  first.low,       first.close,    first.volume};
    for (std::size_t i = begin + 1; i < end; ++i) {
      const auto& bar = bars_[i];
      merged.high = std::max(merged.high, bar.high);
      merged.low = std::min(merged.low, bar.low);
      merged.close = bar.close;
      merged.close_ts = bar.close_ts;
      merged.volume += bar.volume;
    }
    slot.bars.push_back(merged);
  }
  slot.built = true;
}

CandleWidget::LodBar CandleWidget::lodBar(std::size_t raw_index, std::size_t step) const noexcept {
  if (bars_.empty()) return {};
  step = std::min(step, qft::chart::kMaxLodStep);
  raw_index = std::min(raw_index, bars_.size() - 1);
  if (step <= 1) {
    const auto& bar = bars_[raw_index];
    return {bar.ts, bar.close_ts, bar.open, bar.high, bar.low, bar.close, bar.volume};
  }
  const std::size_t level = qft::chart::lod_level_index(step);
  if (level >= lod_levels_.size() || !lod_levels_[level].built ||
      lod_levels_[level].bars.empty()) {
    // 该层尚未构建（例如调用方还没触发 paint）：退回原始 bar，保证数据正确。
    const auto& bar = bars_[raw_index];
    return {bar.ts, bar.close_ts, bar.open, bar.high, bar.low, bar.close, bar.volume};
  }
  const auto& bucket = lod_levels_[level].bars;
  return bucket[std::min(raw_index / step, bucket.size() - 1)];
}

void CandleWidget::prependBars(std::vector<qft::storage::BarRow> older) {
  if (older.empty()) return;
  const std::size_t added = older.size();
  const std::size_t old_first = first_;
  // deque 头部插入只搬移新增页的分块，不会像 vector 那样 memmove 全部百万根。
  bars_.insert(bars_.begin(), std::make_move_iterator(older.begin()),
               std::make_move_iterator(older.end()));
  // 增量 MA：deque 头部扩 added 位，只重算新增段和它的 period-1 个预热窗口。
  // 1M 根时不再做三次全量 SMA（约 3M 次浮点），单次 prepend 压到毫秒级。
  prependSma(ma5_, kMaShort, added);
  prependSma(ma10_, kMaMedium, added);
  prependSma(ma20_, kMaLong, added);
  invalidateLod();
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
  const auto assign = [](MaSeries& target, const std::vector<std::optional<double>>& values) {
    target.assign(values.begin(), values.end());
  };
  assign(ma5_, qft::indicators::sma(closes, kMaShort));
  assign(ma10_, qft::indicators::sma(closes, kMaMedium));
  assign(ma20_, qft::indicators::sma(closes, kMaLong));
}

void CandleWidget::prependSma(MaSeries& series, std::size_t period, std::size_t added) {
  // 正确性：SMA[i] 只依赖 closes[i-period+1..i]。前置 added 根后，旧下标 j
  // 变成 j+added，其窗口内容不变，旧值原样保留；只有新的前 added+period-1
  // 个位置窗口里含新增数据，需要重算。deque 头插避免在百万根上整体右移。
  if (period == 0 || added == 0 || bars_.size() < added) return;
  series.insert(series.begin(), added, std::nullopt);
  const std::size_t recompute = std::min(bars_.size(), added + period - 1);
  double sum = 0.0;
  for (std::size_t i = 0; i < recompute; ++i) {
    sum += static_cast<double>(bars_[i].close);
    if (i >= period) sum -= static_cast<double>(bars_[i - period].close);
    series[i] = (i + 1 >= period) ? std::optional<double>{sum / static_cast<double>(period)}
                                  : std::nullopt;
  }
}

void CandleWidget::refreshTailSma(MaSeries& series, std::size_t period) {
  if (period == 0 || bars_.empty()) return;
  if (series.size() < bars_.size()) series.resize(bars_.size(), std::nullopt);
  // 只有末尾 period-1 个窗口包含被改动的末根，前面的窗口内容不变。
  const std::size_t tail = std::min<std::size_t>(period - 1, bars_.size());
  const std::size_t begin = bars_.size() - tail;
  double sum = 0.0;
  // 从窗口起点重新累加，避免依赖早先缓存的 sum（末根被替换后旧 sum 已失效）。
  for (std::size_t i = begin; i < bars_.size(); ++i) {
    const std::size_t window_start = (i + 1 > period) ? i + 1 - period : 0;
    sum = 0.0;
    for (std::size_t j = window_start; j <= i; ++j) {
      sum += static_cast<double>(bars_[j].close);
    }
    series[i] = (i + 1 >= period) ? std::optional<double>{sum / static_cast<double>(period)}
                                  : std::nullopt;
  }
}

void CandleWidget::updateLastBar(const qft::storage::BarRow& bar) {
  if (bars_.empty() || bars_.back().ts != bar.ts) {
    bars_.push_back(bar);
    ma5_.push_back(std::nullopt);
    ma10_.push_back(std::nullopt);
    ma20_.push_back(std::nullopt);
    // 视窗跟随最新根：保持可见根数不变，只把 first_ 往前挪。
    if (bars_.size() > visible_count_) first_ = bars_.size() - visible_count_;
  } else {
    bars_.back() = bar;
  }
  refreshTailSma(ma5_, kMaShort);
  refreshTailSma(ma10_, kMaMedium);
  refreshTailSma(ma20_, kMaLong);
  // 刻意不 invalidateLod()：粗层只影响最后一桶，下次正常重建跟上即可。
  // step=1 时 paintEvent 直接读 bars_，末根立即呈现。
  update();  // Qt 会合并同一帧内的多次请求，30Hz 不会变成 30 次重绘。
}

void CandleWidget::addGap(std::int64_t start_ns, std::int64_t end_ns) {
  if (end_ns <= start_ns) return;
  gaps_.push_back(FeedGap{start_ns, end_ns});
  // 长稳运行不能让缺口数组无限增长；超出上限丢最早的，图上最近的缺口优先。
  constexpr std::size_t kMaxGaps = 256;
  if (gaps_.size() > kMaxGaps) gaps_.erase(gaps_.begin(), gaps_.end() - kMaxGaps);
  update();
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
  if (!volume_visible_) {
    // 关掉副图后价格区吃掉全部高度，成交量不再预留 22%。
    box.price_height = body_height;
    box.volume_top = box.top + body_height;
    box.volume_height = 0;
    return box;
  }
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
  painter.fillRect(rect(), t_.canvas);
  if (bars_.empty()) {
    drawEmptyState(painter);
    drawLoadingState(painter);
    return;
  }

  const auto box = plotBox();
  const std::size_t end = std::min(first_ + visible_count_, bars_.size());
  const std::size_t step = qft::chart::lod_bucket_step(
      visible_count_, std::max<std::size_t>(2, static_cast<std::size_t>(box.width)));
  // 只构建当前 step 需要的那一层；无效层在 prepend/setBars 时已标记。
  ensureLod(step);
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
    if (!ma_visible_) continue;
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
  drawGaps(painter, box);  // 灰带在底层，蜡烛与 MA 覆盖其上仍然可读
  drawCandles(painter, box, min_price, max_price, max_volume, step);
  drawLastPrice(painter, box, min_price, max_price);
  drawCrosshair(painter, box, min_price, max_price);
  drawLoadingState(painter);
}

void CandleWidget::drawLastPrice(QPainter& painter, const PlotBox& box, double min_price,
                                 double max_price) const {
  if (bars_.empty() || max_price <= min_price) return;
  const double price = static_cast<double>(bars_.back().close);
  const double ratio = (max_price - price) / (max_price - min_price);
  if (ratio < 0.0 || ratio > 1.0) return;

  const int y = box.top + static_cast<int>(ratio * box.price_height);
  QPen pen(t_.border2);
  pen.setWidth(1);
  pen.setStyle(Qt::DashLine);
  painter.setPen(pen);
  painter.drawLine(box.left, y, box.left + box.width, y);

  // 价格轴上的标签底色改用面板色，正好盖住该处的刻度文字。
  const bool rising = bars_.size() < 2 || bars_.back().close >= bars_[bars_.size() - 2].close;
  const QRectF tag(box.left + box.width + 2, y - 9, kMarginRight - 4, 18);
  painter.fillRect(tag, t_.panel);
  painter.setPen(rising ? t_.up : t_.down);
  painter.drawText(tag, Qt::AlignLeft | Qt::AlignVCenter, fixed_price(price));
}
void CandleWidget::drawEmptyState(QPainter& painter) const {
  painter.setPen(t_.text2);
  painter.drawText(rect(), Qt::AlignCenter,
                   QStringLiteral("数据湖里还没有 K 线\n请先 qft-cli import csv ..."));
}

void CandleWidget::drawLoadingState(QPainter& painter) const {
  if (!loading_) return;
  const QRect badge(width() / 2 - 54, 6, 108, 20);
  painter.setPen(Qt::NoPen);
  painter.setBrush(QColor(30, 34, 43, 235));
  painter.drawRect(badge);
  painter.setPen(t_.text);
  painter.drawText(badge, Qt::AlignCenter, QStringLiteral("加载中…"));
}

void CandleWidget::drawGrid(QPainter& painter, const PlotBox& box, double min_price,
                            double max_price, double max_volume) const {
  QPen pen(t_.grid);
  pen.setWidth(1);

  for (int i = 0; i <= 4; ++i) {
    const double ratio = i / 4.0;
    const int y = box.top + static_cast<int>(ratio * box.price_height);
    painter.setPen(pen);
    painter.drawLine(box.left, y, box.left + box.width, y);
    const double price = max_price - ratio * (max_price - min_price);
    // 刻度文字必须用浅色画笔；沿用网格的深灰等于没画。
    painter.setPen(t_.text2);
    painter.drawText(QRectF(box.left + box.width + 6, y - 9, kMarginRight - 10, 18),
                     Qt::AlignLeft | Qt::AlignVCenter, fixed_price(price));
  }

  if (!volume_visible_) return;
  const int volume_y = box.volume_top + box.volume_height;
  painter.setPen(pen);
  painter.drawLine(box.left, volume_y, box.left + box.width, volume_y);
  painter.setPen(t_.text2);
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
    painter.setPen(t_.text2);
    // 首尾刻度贴着绘图区边界，居中会把半个标签画到画布外，按边对齐。
    const bool first_tick = i == 0;
    const bool last_tick = i == 4;
    const QRectF label_rect(first_tick ? x - 2 : (last_tick ? x - 102 : x - 52), volume_y + 4, 104, 18);
    painter.drawText(label_rect,
                     first_tick ? Qt::AlignLeft : (last_tick ? Qt::AlignRight : Qt::AlignHCenter),
                     axis_time(bars_[index].ts, span_ns));
  }
}

void CandleWidget::drawGaps(QPainter& painter, const PlotBox& box) const {
  if (gaps_.empty()) return;
  const double pixel_per_bar = barWidth();
  const int bottom = box.volume_top + box.volume_height;
  // bars_ 按 ts 升序：用二分把时间区间映射成原始下标，缩放/翻页后位置不会漂。
  const auto index_of_ts = [this](std::int64_t ts, bool upper) {
    if (upper) {
      return static_cast<std::size_t>(
          std::upper_bound(bars_.begin(), bars_.end(), ts,
                           [](std::int64_t value, const qft::storage::BarRow& bar) {
                             return value < bar.ts;
                           }) -
          bars_.begin());
    }
    return static_cast<std::size_t>(
        std::lower_bound(bars_.begin(), bars_.end(), ts,
                         [](const qft::storage::BarRow& bar, std::int64_t value) {
                           return bar.ts < value;
                         }) -
        bars_.begin());
  };
  painter.setPen(Qt::NoPen);
  painter.setBrush(QColor(150, 156, 170, 46));
  for (const FeedGap& gap : gaps_) {
    const auto begin = index_of_ts(gap.start_ns, false);
    const auto end = index_of_ts(gap.end_ns, true);
    if (begin >= end) continue;  // 该缺口落在当前可见数据之外
    const double left = std::max(static_cast<double>(box.left),
                                 box.left + (static_cast<double>(begin) - first_) * pixel_per_bar);
    const double right =
        std::min(static_cast<double>(box.left + box.width),
                 box.left + (static_cast<double>(end) - first_) * pixel_per_bar);
    if (right <= left) continue;
    painter.drawRect(QRectF(left, box.top, right - left, bottom - box.top));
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
    return box.left + (center - static_cast<double>(first_)) * pixel_per_bar;
  };

  for (std::size_t bucket = bucket_first; bucket < bucket_end; ++bucket) {
    const LodBar bar = lodBar(bucket * bucket_step, bucket_step);
    const bool up = bar.close >= bar.open;
    const QColor color = up ? t_.up : t_.down;
    const double x = x_of_bucket(bucket);
    painter.setPen(QPen(color, 1));
    painter.drawLine(static_cast<int>(x), y_price(bar.high), static_cast<int>(x), y_price(bar.low));

    const int y_open = y_price(static_cast<double>(bar.open));
    const int y_close = y_price(static_cast<double>(bar.close));
    const QRectF body(x - body_width / 2.0, std::min(y_open, y_close), body_width,
                      std::max(1, std::abs(y_close - y_open)));
    painter.setBrush(QBrush(up ? color : QColor(color.red(), color.green(), color.blue(), 190)));
    painter.drawRect(body);

    if (volume_visible_) {
      const int vol_height = static_cast<int>(bar.volume / max_volume * box.volume_height);
      painter.fillRect(QRectF(x - body_width / 2.0, volume_y - std::max(1, vol_height), body_width,
                              std::max(1, vol_height)),
                       QColor(color.red(), color.green(), color.blue(), 150));
    }
  }
  painter.setBrush(Qt::NoBrush);
  if (!ma_visible_) return;

  const std::array<std::size_t, 3> periods{kMaShort, kMaMedium, kMaLong};
  const std::array<std::pair<const MaSeries*, QColor>, 3> mas{{
      {&ma5_, t_.ma5}, {&ma10_, t_.ma10}, {&ma20_, t_.ma20},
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
    if (legend_visible_) {
      painter.drawText(QRectF(legend_x, box.top - 20, 108, 16), Qt::AlignLeft,
                       QStringLiteral("MA%1 %2").arg(periods[m]).arg(value));
    }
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

  QPen cross(t_.text);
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
  painter.setPen(t_.text);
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
  if (hover_callback_) hover_callback_(hoveredBarIndex());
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

void CandleWidget::mouseDoubleClickEvent(QMouseEvent* event) {
  resetView();
  event->accept();
}

void CandleWidget::keyPressEvent(QKeyEvent* event) {
  if (bars_.empty()) {
    QWidget::keyPressEvent(event);
    return;
  }
  switch (event->key()) {
    case Qt::Key_Home:
      jumpToEarliest();
      event->accept();
      break;
    case Qt::Key_End:
      jumpToLatest();
      event->accept();
      break;
    case Qt::Key_0:  // 一键全览，百万根也能立刻看到整体轮廓
      zoomToAll();
      event->accept();
      break;
    default:
      QWidget::keyPressEvent(event);
      break;
  }
}

void CandleWidget::jumpToEarliest() {
  if (bars_.empty()) return;
  first_ = 0;
  requestEarlierIfNeeded(true);  // 到最早端时继续请求更早一页
  update();
}

void CandleWidget::jumpToLatest() {
  if (bars_.empty()) return;
  first_ = bars_.size() - visible_count_;
  update();
}

void CandleWidget::resetView() {
  if (bars_.empty()) return;
  visible_count_ = qft::chart::initial_visible(bars_.size(), kDefaultVisible, kMinVisible,
                                               kMaxVisible);
  first_ = bars_.size() - visible_count_;
  update();
}

void CandleWidget::zoomToAll() {
  if (bars_.empty()) return;
  first_ = 0;
  visible_count_ = qft::chart::clamp_visible(bars_.size(), bars_.size(), kMinVisible, kMaxVisible);
  update();
}

void CandleWidget::leaveEvent(QEvent*) {
  if (!panning_) {
    mouse_x_ = -1;
    mouse_y_ = -1;
    if (hover_callback_) hover_callback_(-1);
    update();
  }
}

// 与 drawCrosshair 用同一套坐标换算，保证头栏 OHLC 与图上竖线指向同一根 bar。
int CandleWidget::hoveredBarIndex() const {
  if (bars_.empty()) return -1;
  const auto box = plotBox();
  if (mouse_x_ < box.left || mouse_x_ > box.left + box.width || mouse_y_ < box.top ||
      mouse_y_ > box.volume_top + box.volume_height) {
    return -1;
  }
  const double step = barWidth();
  if (step <= 0.0) return -1;
  const auto offset =
      static_cast<std::size_t>(std::max(0.0, std::floor((mouse_x_ - box.left) / step)));
  return static_cast<int>(std::min(first_ + offset, bars_.size() - 1));
}

void CandleWidget::resizeEvent(QResizeEvent*) { clampView(); }
