#include "candle_widget.hpp"
#include "live_feed_bridge.hpp"
#include "ui/icons.hpp"
#include "ui/theme/theme.hpp"
#include "ui/widgets/audit_models.hpp"
#include "ui/widgets/bottom_dock.hpp"
#include "ui/widgets/chart_panel.hpp"
#include "ui/widgets/status_bar.hpp"
#include "ui/widgets/top_bar.hpp"
#include "ui/widgets/trade_panel.hpp"
#include "ui/widgets/watchlist_panel.hpp"

#include <qft/market/binance_feed.hpp>
#include <qft/market/binance.hpp>

#include <QApplication>
#include <QCloseEvent>
#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFuture>
#include <QFutureWatcher>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QImage>
#include <QPixmap>
#include <QItemSelectionModel>
#include <QLabel>
#include <QMainWindow>
#include <QSettings>
#include <QSet>
#include <QSignalBlocker>
#include <QSplitter>
#include <QStandardPaths>
#include <QStatusBar>
#include <QTime>
#include <QTimer>
#include <QVBoxLayout>
#include <QWidget>
#include <QtConcurrent/QtConcurrentRun>

#include <qft/core/config.hpp>
#include <qft/core/log.hpp>
#include <qft/core/result.hpp>
#include <qft/core/version.hpp>
#include <qft/storage/bar_store.hpp>
#include <qft/storage/order_store.hpp>
#include <qft/storage/reference_data.hpp>

#include <algorithm>
#include <deque>
#include <filesystem>
#include <iostream>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace {

using BarsResult = qft::core::Result<std::vector<qft::storage::BarRow>>;
using SharedBarsResult = std::shared_ptr<BarsResult>;

using SharedAuditLoad = std::shared_ptr<qft::ui::AuditLoadResult>;

SharedAuditLoad fetch_audit(const std::filesystem::path& audit_db,
                            const qft::ui::AuditWatermark& watermark) {
    auto result = std::make_shared<qft::ui::AuditLoadResult>();
    *result = qft::ui::loadAuditSnapshotIfChanged(audit_db, watermark);
    return result;
}

// 派生周期按这个顺序排在下拉框前面，数据湖里实际不存在的不列。
const std::vector<QString> kPreferredTimeframes{"1m", "5m", "15m", "30m", "1h", "4h", "1d"};

struct LiveOptions {
  bool enabled = false;
  QString symbol;
  std::string ws_base;
};

// 价格在存储层是 1e-8 定点整数，UI 只认 double。
double to_price(std::int64_t raw) { return static_cast<double>(raw) / 1e8; }

std::vector<QString> available_timeframes(const std::filesystem::path& data_root) {
  const auto stored = qft::storage::list_bar_timeframes(data_root);
  QSet<QString> present;
  for (const auto& tf : stored) present.insert(QString::fromStdString(tf));
  if (present.contains(QStringLiteral("1m"))) {
    // 5m/15m/1h 由 1m 聚合得到，不必单独导入。
    present.insert(QStringLiteral("5m"));
    present.insert(QStringLiteral("15m"));
    present.insert(QStringLiteral("1h"));
  }
  std::vector<QString> result;
  for (const auto& preferred : kPreferredTimeframes) {
    if (present.contains(preferred)) {
      result.push_back(preferred);
      present.remove(preferred);
    }
  }
  // 自定义周期（例如 2m）按字典序追加，不让它们凭空消失。
  std::vector<QString> rest(present.begin(), present.end());
  std::sort(rest.begin(), rest.end());
  result.insert(result.end(), rest.begin(), rest.end());
  return result;
}

// 5m/15m/1h 走 DuckDB 聚合；其余周期走 1m 原样读取。
struct QuerySpec {
  qft::storage::RecentBarsOptions recent;
  qft::storage::AggregatedBarsOptions aggregated;
  bool use_aggregated = false;
};

SharedBarsResult fetch_bars(const QuerySpec& spec) {
  if (spec.use_aggregated) {
    return std::make_shared<BarsResult>(
        qft::storage::load_aggregated_bars(spec.aggregated));
  }
  return std::make_shared<BarsResult>(qft::storage::load_recent_bars(spec.recent));
}

// 头栏上的 MA 数值：与 CandleWidget 一样用简单移动平均，取最后 N 根收盘价。
double simple_ma(const std::deque<qft::storage::BarRow>& bars, std::size_t window) {
  if (bars.size() < window) return 0.0;
  double sum = 0.0;
  for (std::size_t i = bars.size() - window; i < bars.size(); ++i) {
    sum += to_price(bars[i].close);
  }
  return sum / static_cast<double>(window);
}

class MainWindow : public QMainWindow {
 public:
  MainWindow(const std::filesystem::path& data_root, bool bench_mode, bool bench_lod = false,
             bool bench_cycle = false, bool bench_paging = false,
             const LiveOptions& live = {}, const ThemeTokens& tokens = darkTheme(),
             const std::filesystem::path& audit_db = {}, QWidget* parent = nullptr)
      : QMainWindow(parent),
        data_root_(data_root),
        t_(tokens),
        bench_mode_(bench_mode),
        bench_lod_(bench_lod),
        bench_cycle_(bench_cycle),
        bench_paging_(bench_paging) {
    setWindowTitle(QStringLiteral("qfterm - 量化金融终端"));
    resize(1440, 900);

    // 竖向三段：顶栏 / 三栏工作区 / 底部工作区，最后是状态栏。
    auto* central = new QWidget(this);
    setCentralWidget(central);
    auto* column = new QVBoxLayout(central);
    column->setContentsMargins(0, 0, 0, 0);
    column->setSpacing(0);

    top_bar_ = new qft::ui::TopBar(t_, central);
    column->addWidget(top_bar_, 0);

    watchlist_ = new qft::ui::WatchlistPanel(t_, central);
    chart_panel_ = new qft::ui::ChartPanel(t_, central);
    chart_ = chart_panel_->chart();
    // 头栏已经显示 MA 数值，画布内不再重复画图例。
    chart_->setLegendVisible(false);
    trade_panel_ = new qft::ui::TradePanel(t_, central);

    auto* splitter = new QSplitter(Qt::Horizontal, central);
    splitter->setObjectName("mainSplitter");
    splitter->setHandleWidth(1);
    splitter->setChildrenCollapsible(false);
    splitter->addWidget(watchlist_);
    splitter->addWidget(chart_panel_);
    splitter->addWidget(trade_panel_);
    splitter->setStretchFactor(0, 0);
    splitter->setStretchFactor(1, 1);
    splitter->setStretchFactor(2, 0);
    splitter->setSizes(QList<int>{300, 760, 320});
    column->addWidget(splitter, 1);

    bottom_dock_ = new qft::ui::BottomDock(t_, central);
    bottom_dock_->setMinimumHeight(120);
    bottom_dock_->setMaximumHeight(320);
    column->addWidget(bottom_dock_, 0);

    // 审计库只读接入：qft-trade 写 SQLite，qfterm 每秒重读一次快照。
    // 文件还没生成时不创建空库，底部表格保持明确空态。
    audit_db_ = audit_db.empty() ? std::filesystem::path{"data/orders.db"} : audit_db;
    audit_watcher_ = new QFutureWatcher<SharedAuditLoad>(this);
    launch_audit_refresh();
    connect(&audit_timer_, &QTimer::timeout, this, &MainWindow::launch_audit_refresh);
    audit_timer_.start(1000);

    // 自绘状态栏替代原生 QStatusBar：原生控件会带 sunken 边框与默认高度。
    status_bar_ = new qft::ui::StatusBar(t_, this);
    column->addWidget(status_bar_, 0);
    statusBar()->hide();

    tick_timer_.setInterval(1000);
    connect(&tick_timer_, &QTimer::timeout, this, [this]() {
      status_bar_->setClock(QTime::currentTime().toString(QStringLiteral("HH:mm:ss")));
    });
    tick_timer_.start();
    status_bar_->setClock(QTime::currentTime().toString(QStringLiteral("HH:mm:ss")));

    settings_ = new QSettings(
        QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation) + QStringLiteral("/qfterm.ini"),
        QSettings::IniFormat, this);
    restoreGeometry(settings_->value(QStringLiteral("mainWindow/geometry")).toByteArray());
    restoreState(settings_->value(QStringLiteral("mainWindow/state")).toByteArray(), 0);
    symbol_ = settings_->value(QStringLiteral("view/symbol")).toString();
    timeframe_ = settings_->value(QStringLiteral("view/timeframe"), QStringLiteral("1m")).toString();

    populate_watchlist();
    populate_timeframes();

    // 恢复上次查看的合约；配置里没有或已不在列表时落到第一行。
    if (symbol_.isEmpty() || !row_symbols_.contains(symbol_)) {
      symbol_ = row_symbols_.value(0);
    }
    if (!symbol_.isEmpty()) watchlist_->setCurrentSymbol(symbol_);
    if (symbol_.isEmpty()) {
      // 列表与元数据都为空时也要能展示空态，不编造合约。
      chart_panel_->setInstrument(QString(), QString(), QString());
    }

    if (live.enabled) {
      symbol_ = live.symbol;
      timeframe_ = QStringLiteral("1m");
      chart_panel_->setCurrentTimeframe(timeframe_);
      watchlist_->setCurrentSymbol(symbol_);
    }

    connect(watchlist_, &qft::ui::WatchlistPanel::symbolActivated, this,
            [this](const QString& symbol) {
              if (symbol.isEmpty() || symbol == symbol_) return;
              stop_live_if_mismatched(QStringLiteral("合约"));
              symbol_ = symbol;
              load_symbol(false, 0);
            });
    connect(chart_panel_, &qft::ui::ChartPanel::timeframeActivated, this,
            [this](const QString& timeframe) {
              if (timeframe.isEmpty() || timeframe == timeframe_) return;
              stop_live_if_mismatched(QStringLiteral("周期"));
              timeframe_ = timeframe;
              load_symbol(false, 0);
            });
    connect(chart_panel_, &qft::ui::ChartPanel::maToggled, this,
            [this](bool on) { chart_->setMaVisible(on); });
    connect(chart_panel_, &qft::ui::ChartPanel::volToggled, this,
            [this](bool on) { chart_->setVolumeVisible(on); });
    connect(top_bar_, &qft::ui::TopBar::refreshRequested, this, [this]() { load_symbol(false, 0); });
    connect(top_bar_, &qft::ui::TopBar::searchChanged, this,
            [this](const QString& text) { watchlist_->setFilter(text); });

    watcher_ = new QFutureWatcher<SharedBarsResult>(this);

    chart_->setPagingThreshold(page_size_);
    chart_->setEarlierBarsCallback([this](qft::storage::TimestampNs before_ns) {
      load_symbol(true, before_ns);
    });

    if (!bench_mode_) {
      load_symbol(false, 0);
    }

    if (live.enabled) start_live(live.ws_base, data_root);
  }

  // bench 的 symbol 由 main() 通过 --symbol 传入，必须等 set_bench_symbol() 之后再跑，
  // 否则会拿设置里恢复的合约去测，测出来的数和命令行要的不是一回事。
  void run_bench() {
    if (bench_lod_) {
      load_lod_benchmark();
      return;
    }
    if (bench_cycle_) {
      for (const char* tf : {"1m", "5m", "15m", "1h"}) {
        timeframe_ = QString::fromLatin1(tf);
        load_symbol_sync();
      }
      return;
    }
    load_symbol_sync();
  }

  void set_bench_symbol(const QString& symbol) {
    if (symbol.isEmpty()) return;
    symbol_ = symbol;
    watchlist_->setCurrentSymbol(symbol);
  }

  void start_live(const std::string& ws_base, const std::filesystem::path& data_root) {
    qft::market::BinanceConfig config;
    config.symbol = symbol_.toStdString();
    if (!ws_base.empty()) config.base_url = ws_base;
    bridge_ = new LiveFeedBridge(std::make_unique<qft::market::BinancePort>(config), this);
    bridge_->set_symbol(symbol_);
    bridge_->set_gap_log_dir(data_root / "gaps" / "binance");
    connect(bridge_, &LiveFeedBridge::barUpdated, this,
            [this](const qft::storage::BarRow& bar) { on_live_bar(bar); });
    connect(bridge_, &LiveFeedBridge::gapAdded, this,
            [this](qint64 start_ns, qint64 end_ns) { on_live_gap(start_ns, end_ns); });
    connect(bridge_, &LiveFeedBridge::errorOccurred, this,
            [this](const QString& message) { status_bar_->showMessage(message, 8000); });
    if (!bridge_->start()) {
      status_bar_->setFeedState(QStringLiteral("bad"), QStringLiteral("行情启动失败"),
                                bridge_->last_error());
      status_bar_->showMessage(QStringLiteral("实时行情启动失败：%1").arg(bridge_->last_error()),
                               8000);
      return;
    }
    msgs_timer_.start();
    last_msgs_total_ = bridge_->stats().msgs_total;
    last_msgs_elapsed_ms_ = 0;
    connect(&live_status_timer_, &QTimer::timeout, this, [this]() { update_live_status(); });
    live_status_timer_.start(500);
    status_bar_->showMessage(QStringLiteral("实时行情已连接 %1").arg(symbol_), 4000);
    top_bar_->setConnected(true, QStringLiteral("行情已连接"));
  }

  void stop_live_if_mismatched(const QString& reason) {
    if (!bridge_ || !bridge_->running()) return;
    bridge_->stop();  // 末根已收口，切换后不混用两个合约的数据
    live_status_timer_.stop();
    top_bar_->setConnected(false, QStringLiteral("行情未连接"));
    status_bar_->showMessage(QStringLiteral("切换%1后已停止实时行情（末根已收口）").arg(reason),
                             5000);
  }

  void on_live_bar(const qft::storage::BarRow& bar) {
    chart_->updateLastBar(bar);
    chart_->setLoading(false);
  }

  void on_live_gap(qint64 start_ns, qint64 end_ns) {
    chart_->addGap(start_ns, end_ns);
    status_bar_->showMessage(QStringLiteral("行情缺口 %1 ~ %2，图上已标注").arg(start_ns).arg(end_ns),
                             5000);
  }

  void update_live_status() {
    if (!bridge_) return;
    const auto stats = bridge_->stats();
    const qint64 elapsed = msgs_timer_.elapsed();
    if (elapsed > 0) {
      const double dt = static_cast<double>(elapsed - last_msgs_elapsed_ms_) / 1000.0;
      if (dt > 0.05) {
        msgs_per_sec_ = static_cast<double>(stats.msgs_total - last_msgs_total_) / dt;
        last_msgs_total_ = stats.msgs_total;
        last_msgs_elapsed_ms_ = elapsed;
      }
    }
    const std::int64_t latency = bridge_->latency_ms();
    latencies_.push_back(latency);
    if (latencies_.size() > 100) latencies_.pop_front();
    std::deque<std::int64_t> sorted = latencies_;
    std::sort(sorted.begin(), sorted.end());
    const std::int64_t p99 = sorted[std::min<std::size_t>(sorted.size() - 1, sorted.size() * 99 / 100)];
    const QString state = p99 > 5000 ? QStringLiteral("bad")
                          : p99 > 1000 ? QStringLiteral("warn")
                                       : QStringLiteral("ok");
    status_bar_->setFeedState(
        state,
        QStringLiteral("延迟 %1ms · p99 %2ms · %3 msg/s")
            .arg(latency)
            .arg(p99)
            .arg(msgs_per_sec_, 0, 'f', 1),
        QStringLiteral("feed=%1 丢弃=%2 重连=%3 缺口=%4")
            .arg(qft::market::feed_state_name(bridge_->state()))
            .arg(bridge_->dropped_ticks())
            .arg(stats.reconnect_count)
            .arg(bridge_->gap_count()));
    status_bar_->setGaps(static_cast<int>(bridge_->gap_count()));
  }

  void run_paging_benchmark() {
    qft::storage::RecentBarsOptions options{data_root_, exchange_for(symbol_).toStdString(),
                                            symbol_.toStdString(), std::string("1m"), 1000000, 0};
    auto loaded = qft::storage::load_recent_bars(options);
    if (!loaded || loaded->size() < 20000) {
      std::cerr << "BENCH-PAGING failed: need >= 20000 bars, got "
                << (loaded ? static_cast<int>(loaded->size()) : 0) << '\n';
      return;
    }
    std::vector<qft::storage::BarRow> all = std::move(*loaded);
    const std::size_t page = 5000;
    std::vector<qft::storage::BarRow> first(all.end() - page, all.end());
    all.resize(all.size() - page);
    chart_->setBars(std::move(first));
    repaint();
    QApplication::processEvents();

    std::vector<double> prepend_ms;
    std::vector<double> frame_ms;
    QElapsedTimer timer;
    std::size_t pages = 0;
    while (all.size() >= page) {
      std::vector<qft::storage::BarRow> older(all.end() - page, all.end());
      all.resize(all.size() - page);
      timer.restart();
      chart_->prependBars(std::move(older));
      prepend_ms.push_back(static_cast<double>(timer.elapsed()));
      // 强制真实 GUI 绘制一次（update 是异步的），把 paint 也计入整帧。
      timer.restart();
      repaint();
      QApplication::processEvents();
      frame_ms.push_back(static_cast<double>(timer.elapsed()));
      ++pages;
    }
    const auto summarize = [](std::vector<double> v) {
      std::sort(v.begin(), v.end());
      const auto at = [&](double q) {
        return v[std::min<std::size_t>(v.size() - 1,
                                       static_cast<std::size_t>(q * (v.size() - 1)))];
      };
      return std::make_pair(at(0.5), std::make_pair(at(0.95), v.back()));
    };
    const auto p = summarize(prepend_ms);
    const auto f = summarize(frame_ms);
    std::cout << "BENCH-PAGING bars=" << chart_->bars().size() << " pages=" << pages
              << " prepend_p50_ms=" << p.first << " prepend_p95_ms=" << p.second.first
              << " prepend_max_ms=" << p.second.second
              << " frame_p50_ms=" << f.first << " frame_p95_ms=" << f.second.first
              << " frame_max_ms=" << f.second.second << '\n';
  }

  void closeEvent(QCloseEvent* event) override {
    settings_->setValue(QStringLiteral("mainWindow/geometry"), saveGeometry());
    settings_->setValue(QStringLiteral("mainWindow/state"), saveState());
    settings_->setValue(QStringLiteral("view/symbol"), symbol_);
    settings_->setValue(QStringLiteral("view/timeframe"), timeframe_);
    settings_->sync();
    if (audit_watcher_ != nullptr) {
      QObject::disconnect(audit_watcher_, nullptr, this, nullptr);
      audit_timer_.stop();
      audit_watcher_->cancel();
    }
    if (bridge_) bridge_->stop();  // 停端口 + 排空队列 + 吐末根，避免实时数据丢在内存里
    QMainWindow::closeEvent(event);
  }

 private:
  struct Instrument {
    QString exchange;
    QString name;
  };

  void populate_watchlist() {
    QVector<qft::ui::WatchlistPanel::Row> rows;
    QSet<QString> seen;
    const auto instruments = qft::storage::load_instruments(data_root_);
    if (instruments) {
      for (const auto& row : *instruments) {
        const QString symbol = QString::fromStdString(row.symbol);
        if (symbol.isEmpty() || seen.contains(symbol)) continue;
        seen.insert(symbol);
        const QString exchange = QString::fromStdString(row.exchange);
        const QString name = QString::fromStdString(row.name);
        instruments_[symbol] = Instrument{exchange, name};
        rows.push_back(qft::ui::WatchlistPanel::Row{symbol, name, exchange, 0.0, 0.0, false});
      }
    }
    if (rows.isEmpty()) {
      // 参考数据未导入时仍要有图可看：Python 基准数据集 + 常见国内合约。
      for (const char* fallback : {"BTCUSDT", "rb2601", "IF2601", "cu2601"}) {
        const QString symbol = QString::fromLatin1(fallback);
        if (seen.contains(symbol)) continue;
        seen.insert(symbol);
        const QString exchange = symbol == QStringLiteral("BTCUSDT") ? QStringLiteral("BINANCE")
                                                                    : QStringLiteral("SHFE");
        instruments_[symbol] = Instrument{exchange, QStringLiteral("未导入合约元数据")};
        rows.push_back(qft::ui::WatchlistPanel::Row{
            symbol, QStringLiteral("未导入合约元数据"), exchange, 0.0, 0.0, false});
      }
    }
    if (!symbol_.isEmpty() && !seen.contains(symbol_)) {
      instruments_[symbol_] = Instrument{QStringLiteral("SHFE"), QStringLiteral("上次查看")};
      rows.push_back(qft::ui::WatchlistPanel::Row{symbol_, QStringLiteral("上次查看"),
                                                  QStringLiteral("SHFE"), 0.0, 0.0, false});
    }
    row_symbols_.clear();
    for (const auto& row : rows) row_symbols_.push_back(row.symbol);
    watchlist_->setRows(rows);
  }

  void populate_timeframes() {
    stored_timeframes_.clear();
    for (const auto& tf : qft::storage::list_bar_timeframes(data_root_)) {
      stored_timeframes_.insert(QString::fromStdString(tf));
    }
    QStringList timeframes;
    for (const auto& tf : available_timeframes(data_root_)) timeframes.push_back(tf);
    if (timeframes.isEmpty()) timeframes.push_back(timeframe_);
    if (!timeframes.contains(timeframe_)) timeframe_ = timeframes.first();
    chart_panel_->setTimeframes(timeframes, timeframe_);
  }

  QString exchange_for(const QString& symbol) const {
    const auto it = instruments_.find(symbol);
    if (it != instruments_.end() && !it->second.exchange.isEmpty()) return it->second.exchange;
    return symbol == QStringLiteral("BTCUSDT") ? QStringLiteral("BINANCE") : QStringLiteral("SHFE");
  }

  QString name_for(const QString& symbol) const {
    const auto it = instruments_.find(symbol);
    return it == instruments_.end() ? QString() : it->second.name;
  }

  // SQLite 只读查询在线程池里跑；UI 线程只收结果并换 model，不再每秒阻塞。
  void launch_audit_refresh() {
    if (audit_watcher_ == nullptr || audit_watcher_->isRunning()) return;
    QObject::disconnect(audit_watcher_, nullptr, this, nullptr);
    connect(audit_watcher_, &QFutureWatcher<SharedAuditLoad>::finished, this,
            &MainWindow::on_audit_finished);
    audit_watcher_->setFuture(
        QtConcurrent::run(fetch_audit, audit_db_, audit_watermark_));
  }

  void on_audit_finished() {
    if (audit_watcher_ == nullptr || audit_watcher_->future().isCanceled()) return;
    const auto result = audit_watcher_->future().result();
    if (!result || !result->changed) return;
    const QString signature = qft::ui::auditSnapshotSignature(result->snapshot);
    if (signature == last_audit_signature_) return;
    last_audit_signature_ = signature;
    audit_watermark_ = result->watermark;
    bottom_dock_->setAuditSnapshot(result->snapshot);
  }

  [[nodiscard]] QuerySpec make_query(qft::storage::TimestampNs before_ns) const {
    QuerySpec spec;
    const auto symbol = symbol_.toStdString();
    const auto exchange = exchange_for(symbol_).toStdString();
    const auto tf = timeframe_.toStdString();
    // 湖里已经有该周期的 parquet 就直接读，不必从 1m 聚合。
    spec.use_aggregated =
        timeframe_ != QStringLiteral("1m") && !stored_timeframes_.contains(timeframe_);
    if (spec.use_aggregated) {
      spec.aggregated.data_root = data_root_;
      spec.aggregated.exchange = exchange;
      spec.aggregated.symbol = symbol;
      spec.aggregated.timeframe = tf;
      // 首屏只显示 240 根，聚合页取 2000 根足够；limit 越大需要回扫的 1m 越多。
      spec.aggregated.limit = std::min<std::size_t>(page_size_, 2000);
      spec.aggregated.before_ns = before_ns;
    } else {
      spec.recent.data_root = data_root_;
      spec.recent.exchange = exchange;
      spec.recent.symbol = symbol;
      spec.recent.timeframe = tf;
      spec.recent.limit = page_size_;
      spec.recent.before_ns = before_ns;
    }
    return spec;
  }

  [[nodiscard]] std::string cache_key(const QuerySpec& spec) const {
    if (spec.use_aggregated) {
      const auto& options = spec.aggregated;
      return std::string{"a|"} + options.data_root.string() + '|' + options.exchange + '|' +
             options.symbol + '|' + options.timeframe + '|' +
             std::to_string(options.before_ns) + '|' + std::to_string(options.limit);
    }
    const auto& options = spec.recent;
    return std::string{"r|"} + options.data_root.string() + '|' + options.exchange + '|' +
           options.symbol + '|' + options.timeframe + '|' +
           std::to_string(options.before_ns) + '|' + std::to_string(options.limit);
  }

  // 翻页阈值必须跟当前页大小一致：1m 是 page_size_(5000)，派生周期是
  // min(page_size_, 2000)。固定用 5000 会让 5m/15m/1h 的 2000 根永远
  // 满足 bars_.size() < threshold，从而永远不请求更早一页。
  void apply_paging_threshold(const QuerySpec& spec) {
    chart_->setPagingThreshold(spec.use_aggregated ? spec.aggregated.limit : spec.recent.limit);
  }

  [[nodiscard]] SharedBarsResult cached_result(const QuerySpec& spec) const {
    const auto it = bar_cache_.find(cache_key(spec));
    if (it == bar_cache_.end()) return {};
    return std::make_shared<BarsResult>(BarsResult::ok(it->second));
  }

  void store_result(const QuerySpec& spec, const SharedBarsResult& result) {
    if (!result || !*result) return;
    const auto key = cache_key(spec);
    if (bar_cache_.size() >= 32) bar_cache_.erase(bar_cache_.begin());
    bar_cache_[key] = result->value();
  }

  void load_symbol(bool earlier_page, qft::storage::TimestampNs before_ns) {
    if (symbol_.isEmpty()) return;
    const auto spec = make_query(before_ns);
    apply_paging_threshold(spec);
    // 新请求先作废旧 watcher 的回调；旧 lambda 即使还在线程池里跑，结果也会被丢弃。
    // 命中缓存也必须作废，否则旧请求回调会在缓存结果之后把旧图覆盖回来。
    QObject::disconnect(watcher_, nullptr, this, nullptr);
    watcher_->cancel();
    // 切回刚才看过的周期不必重新聚合；缓存在 UI 线程访问，避免与线程池竞争。
    if (const auto cached = cached_result(spec)) {
      chart_->setLoading(false);
      apply_result(cached, 0, earlier_page, true);
      return;
    }
    pending_spec_ = spec;
    chart_->setLoading(true);
    status_bar_->showMessage(QStringLiteral("加载 %1 %2 …").arg(symbol_, timeframe_));
    QElapsedTimer timer;
    timer.start();
    connect(watcher_, &QFutureWatcher<SharedBarsResult>::finished, this,
            [this, earlier_page, timer]() {
              load_elapsed_ms_ = timer.elapsed();
              on_load_finished(earlier_page);
            });
    watcher_->setFuture(QtConcurrent::run(fetch_bars, spec));
  }

  void load_symbol_sync() {
    if (symbol_.isEmpty()) return;
    const auto spec = make_query(0);
    apply_paging_threshold(spec);
    QElapsedTimer timer;
    timer.start();
    const auto result = fetch_bars(spec);
    apply_result(result, timer.elapsed(), false);
  }

  void load_lod_benchmark() {
    qft::storage::RecentBarsOptions options;
    options.data_root = data_root_;
    options.exchange = exchange_for(symbol_).toStdString();
    options.symbol = symbol_.toStdString();
    options.timeframe = "1m";
    options.limit = 1000000;
    const auto loaded = qft::storage::load_recent_bars(options);
    if (!loaded) {
      std::cerr << "BENCH-LOD failed: " << loaded.error().message << '\n';
      return;
    }
    chart_->resize(1000, 600);
    chart_->setBars(std::move(*loaded));
    constexpr int kFrames = 60;
    QImage frame_buffer(chart_->size(), QImage::Format_ARGB32);
    QElapsedTimer timer;
    timer.start();
    for (int frame = 0; frame < kFrames; ++frame) {
      // 在全量与首屏档位之间来回缩放，覆盖 LOD 各个层级。
      const double phase = static_cast<double>(frame) / (kFrames - 1);
      const std::size_t count = 240 + static_cast<std::size_t>(
                                         phase * (chart_->bars().size() - 240));
      chart_->setBenchmarkView(chart_->bars().size() > count ? chart_->bars().size() - count : 0,
                               count);
      frame_buffer.fill(Qt::black);
      chart_->render(&frame_buffer);
    }
    const double average_ms = static_cast<double>(timer.elapsed()) / kFrames;
    std::cout << "BENCH-LOD bars=" << chart_->bars().size() << " frames=" << kFrames
              << " avg_ms=" << average_ms << " fps=" << (1000.0 / std::max(average_ms, 0.001))
              << '\n';
  }

  void on_load_finished(bool earlier_page = false) {
    if (watcher_->future().isCanceled()) return;
    chart_->setLoading(false);
    const auto result = watcher_->future().result();
    store_result(pending_spec_, result);
    apply_result(result, load_elapsed_ms_, earlier_page, false);
  }

  void apply_result(const SharedBarsResult& result, qint64 elapsed_ms, bool earlier_page,
                    bool from_cache = false) {
    if (!result || !*result) {
      const QString detail = result ? QString::fromStdString(result->error().message)
                                    : QStringLiteral("未知错误");
      // 翻页失败只提示，不能把已经画好的图清掉；同时复位标记，允许再次尝试。
      chart_->resetEarlierRequest();
      if (earlier_page) {
        status_bar_->showMessage(QStringLiteral("向前翻页失败：%1").arg(detail), 6000);
      } else {
        status_bar_->setInfo(QStringLiteral("无数据：%1 %2").arg(symbol_, timeframe_));
        status_bar_->showMessage(QStringLiteral("无数据：%1 %2 · %3").arg(symbol_, timeframe_, detail),
                                 8000);
        bottom_dock_->appendLog(QStringLiteral("[error] %1 %2: %3").arg(symbol_, timeframe_, detail));
        chart_->setBars({});
        chart_panel_->clearBar();
      }
      return;
    }
    const auto count = result->value().size();
    if (earlier_page && count == 0) {
      // 已到最早端：保留当前图，复位标记以便用户再次拖动时仍可重试。
      chart_->resetEarlierRequest();
      status_bar_->showMessage(QStringLiteral("%1 %2：已到数据最早端").arg(symbol_, timeframe_),
                               4000);
      return;
    }
    if (earlier_page) {
      chart_->prependBars(std::move(result->value()));
    } else {
      chart_->setBars(std::move(result->value()));
    }
    const QString source =
        from_cache ? QStringLiteral("缓存")
                   : (timeframe_ == QStringLiteral("1m") || !pending_spec_.use_aggregated
                          ? QStringLiteral("数据湖")
                          : QStringLiteral("1m 聚合"));
    const QString exchange = exchange_for(symbol_);
    const QString name = name_for(symbol_);
    chart_panel_->setInstrument(symbol_, name, exchange);
    trade_panel_->setInstrument(symbol_, name, exchange);
    if (!chart_->bars().empty()) {
      const auto& bars = chart_->bars();
      const auto& last = bars.back();
      const double close = to_price(last.close);
      const double prev = bars.size() >= 2 ? to_price(bars[bars.size() - 2].close) : 0.0;
      chart_panel_->setBar(to_price(last.open), to_price(last.high), to_price(last.low), close, prev);
      chart_panel_->setIndicators(simple_ma(bars, 5), simple_ma(bars, 10), simple_ma(bars, 20));
      trade_panel_->setLastPrice(close, prev > 0.0 ? (close - prev) / prev * 100.0 : 0.0);
      if (prev > 0.0) {
        watchlist_->updateQuote(symbol_, close, (close - prev) / prev * 100.0);
      } else {
        watchlist_->updateQuote(symbol_, close, 0.0);
      }
    }
    trade_panel_->setDataInfo(static_cast<int>(count), static_cast<int>(chart_->visibleCount()), source, elapsed_ms,
                              bridge_ ? static_cast<int>(bridge_->gap_count()) : 0);
    status_bar_->setInfo(QStringLiteral("%1 %2 · %3 根 · %4 ms")
                             .arg(symbol_, timeframe_)
                             .arg(count)
                             .arg(elapsed_ms));
    setWindowTitle(QStringLiteral("qfterm - %1 %2").arg(symbol_, timeframe_));
    bottom_dock_->appendLog(QStringLiteral("[load] %1 %2 %3 根 %4 ms（%5）")
                                .arg(symbol_, timeframe_)
                                .arg(count)
                                .arg(elapsed_ms)
                                .arg(source));
    if (bench_mode_) {
      std::cout << "BENCH symbol=" << symbol_.toStdString()
                << " tf=" << timeframe_.toStdString() << " bars=" << count
                << " visible=" << chart_->visibleCount() << " load_ms=" << elapsed_ms << '\n';
    }
  }

  std::filesystem::path data_root_;
  ThemeTokens t_;
  bool bench_mode_ = false;
  bool bench_lod_ = false;
  bool bench_cycle_ = false;
  bool bench_paging_ = false;
  std::size_t page_size_ = 5000;  // 首屏多取几页，拖到最左再继续向前翻页
  QSettings* settings_ = nullptr;
  qft::ui::TopBar* top_bar_ = nullptr;
  qft::ui::WatchlistPanel* watchlist_ = nullptr;
  qft::ui::ChartPanel* chart_panel_ = nullptr;
  qft::ui::TradePanel* trade_panel_ = nullptr;
  qft::ui::BottomDock* bottom_dock_ = nullptr;
  qft::ui::StatusBar* status_bar_ = nullptr;
  CandleWidget* chart_ = nullptr;
  QTimer tick_timer_;
  QTimer live_status_timer_;
  QTimer audit_timer_;
  std::filesystem::path audit_db_;
  QString last_audit_signature_;
  qft::ui::AuditWatermark audit_watermark_;
  QFutureWatcher<SharedAuditLoad>* audit_watcher_ = nullptr;
  LiveFeedBridge* bridge_ = nullptr;  // QObject 子对象，由 Qt 析构
  std::deque<std::int64_t> latencies_;
  QElapsedTimer msgs_timer_;
  std::uint64_t last_msgs_total_ = 0;
  qint64 last_msgs_elapsed_ms_ = 0;
  double msgs_per_sec_ = 0.0;
  QFutureWatcher<SharedBarsResult>* watcher_ = nullptr;
  QuerySpec pending_spec_;
  std::map<std::string, std::vector<qft::storage::BarRow>> bar_cache_;
  QSet<QString> stored_timeframes_;
  qint64 load_elapsed_ms_ = 0;
  QStringList row_symbols_;
  QString symbol_;
  QString timeframe_ = QStringLiteral("1m");
  std::map<QString, Instrument> instruments_;
};

}  // namespace

int main(int argc, char* argv[]) {
  QApplication app(argc, argv);
  const ThemeTokens theme = darkTheme();
  applyTheme(app, theme);  // “启动即深色”的唯一开关
  QCoreApplication::setOrganizationName(QStringLiteral("qfterm"));
  QCoreApplication::setApplicationName(QStringLiteral("qfterm"));

  const auto has_flag = [&](const char* flag) {
    for (int i = 1; i < argc; ++i) {
      if (std::string{argv[i]} == flag) return true;
    }
    return false;
  };
  const auto option_value = [&](const char* flag, std::string fallback) {
    for (int i = 1; i + 1 < argc; ++i) {
      if (std::string{argv[i]} == flag) return std::string{argv[i + 1]};
    }
    return fallback;
  };
  const bool bench_lod = has_flag("--bench-lod");
  const bool bench_cycle = has_flag("--bench-cycle");
  const bool bench_paging = has_flag("--bench-paging");
  const bool bench_mode = has_flag("--bench") || bench_lod || bench_cycle || bench_paging;
  LiveOptions live;
  // 基准模式必须可复现：实时推送会污染计时，因此即使传了 --live 也不启动。
  live.enabled = has_flag("--live") && !bench_mode;
  live.symbol = QString::fromStdString(option_value("--live-symbol", "BTCUSDT"));
  live.ws_base = option_value("--ws-base", "");
  // 配置必须先加载：审计库默认与 Bars 共用 data_dir，不能依赖进程 cwd。
  const auto config_result = qft::core::load_config("config/config.toml");
  const qft::core::Config defaults{};
  const auto& config = config_result ? config_result.value() : defaults;
  qft::core::init_log(config.logging.dir, config.logging.level);
  qft::core::log_info(std::string{"qfterm "} + std::string{qft::core::kVersion} + " started");
  const std::filesystem::path data_root{config.general.data_dir};
  const std::string audit_option = option_value("--audit-db", "");
  const std::filesystem::path audit_db =
      audit_option.empty() ? (data_root / "orders.db") : std::filesystem::path{audit_option};

  // 机器自检：不打开窗口，直接把只读投影打到 stdout。M6 联调时可以用它
  // 确认界面读到的是 qft-trade 刚写的那本账，而不是空表或合成数据。
  if (has_flag("--audit-dump")) {
    const auto snapshot = qft::ui::loadAuditSnapshot(audit_db);
    std::cout << "AUDIT-DUMP orders=" << snapshot.orders.size()
              << " trades=" << snapshot.trades.size()
              << " positions=" << snapshot.positions.size()
              << " events=" << snapshot.events.size()
              << " day=" << snapshot.trading_day.toStdString() << '\n';
    if (!snapshot.warning.isEmpty()) {
      std::cout << "AUDIT-DUMP warning=" << snapshot.warning.toStdString() << '\n';
    }
    for (std::size_t i = 0; i < snapshot.orders.size() && i < 3; ++i) {
      const auto& row = snapshot.orders[i];
      std::cout << "ORDER|" << row.time.toStdString() << '|' << row.instrument.toStdString()
                << '|' << row.side.toStdString() << '|' << row.offset.toStdString() << '|'
                << row.price.toStdString() << '|' << row.qty.toStdString() << '|'
                << row.filled.toStdString() << '|' << row.status_text.toStdString() << '|'
                << row.order_no.toStdString() << '\n';
    }
    for (std::size_t i = 0; i < snapshot.trades.size() && i < 3; ++i) {
      const auto& row = snapshot.trades[i];
      std::cout << "TRADE|" << row.time.toStdString() << '|' << row.instrument.toStdString()
                << '|' << row.side.toStdString() << '|' << row.price.toStdString() << '|'
                << row.qty.toStdString() << '|' << row.trade_id.toStdString() << '|'
                << row.order_no.toStdString() << '\n';
    }
    for (const auto& row : snapshot.positions) {
      std::cout << "POSITION|" << row.instrument.toStdString() << '|' << row.qty << '|'
                << row.trading_day.toStdString() << '\n';
    }
    qft::core::shutdown_log();
    return 0;
  }

  MainWindow window{data_root, bench_mode, bench_lod,
                     bench_cycle, bench_paging, live, theme, audit_db};
  if (bench_mode && option_value("--symbol", "").size() > 0) {
    window.set_bench_symbol(QString::fromStdString(option_value("--symbol", "")));
  }
  if (has_flag("--shot")) {
    // 视觉回归用：离屏平台需由调用方设置 QT_QPA_PLATFORM_PLUGIN_PATH 与
    // QT_QPA_FONTDIR（见 scripts/ui-shot.ps1 的注释）。
    const QString output = QString::fromStdString(option_value("--shot", "ui.png"));
    window.show();
    QCoreApplication::processEvents();
    QTimer::singleShot(600, [&window, output]() {
      if (!window.grab().save(output)) {
        std::cerr << "SHOT failed: " << output.toStdString() << '\n';
      } else {
        std::cout << "SHOT " << output.toStdString() << '\n';
      }
      QCoreApplication::quit();
    });
    const int shot_code = app.exec();
    qft::core::shutdown_log();
    return shot_code;
  }
  if (bench_paging) {
    // 真实 GUI：窗口必须 show() 且进入事件循环后才是有效绘制路径。
    window.show();
    QCoreApplication::processEvents();
    window.run_paging_benchmark();
  } else if (bench_mode) {
    window.run_bench();
    qft::core::shutdown_log();
    return 0;
  } else {
    window.show();
  }

  const int exit_code = bench_paging ? 0 : app.exec();
  qft::core::shutdown_log();
  return exit_code;
}
