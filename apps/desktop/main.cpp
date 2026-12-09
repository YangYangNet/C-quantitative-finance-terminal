#include "candle_widget.hpp"
#include "live_feed_bridge.hpp"
#include "ui/icons.hpp"
#include "ui/theme/theme.hpp"

#include <qft/market/binance_feed.hpp>
#include <qft/market/binance.hpp>

#include <QApplication>
#include <QCloseEvent>
#include <QComboBox>
#include <QCoreApplication>
#include <QDir>
#include <QDockWidget>
#include <QElapsedTimer>
#include <QFuture>
#include <QFutureWatcher>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QImage>
#include <QItemSelectionModel>
#include <QLabel>
#include <QListWidget>
#include <QMainWindow>
#include <QSettings>
#include <QSet>
#include <QSignalBlocker>
#include <QStandardPaths>
#include <QStatusBar>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>
#include <QWidget>
#include <QtConcurrent/QtConcurrentRun>

#include <qft/core/config.hpp>
#include <qft/core/log.hpp>
#include <qft/core/result.hpp>
#include <qft/core/version.hpp>
#include <qft/storage/bar_store.hpp>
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

// 派生周期按这个顺序排在下拉框前面，数据湖里实际不存在的不列。
const std::vector<QString> kPreferredTimeframes{"1m", "5m", "15m", "30m", "1h", "4h", "1d"};

struct LiveOptions {
  bool enabled = false;
  QString symbol;
  std::string ws_base;
};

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

class MainWindow : public QMainWindow {
 public:
  MainWindow(const std::filesystem::path& data_root, bool bench_mode, bool bench_lod = false,
             bool bench_cycle = false, bool bench_paging = false,
             const LiveOptions& live = {}, const ThemeTokens& tokens = darkTheme(),
             QWidget* parent = nullptr)
      : QMainWindow(parent),
        data_root_(data_root),
        t_(tokens),
        bench_mode_(bench_mode),
        bench_lod_(bench_lod),
        bench_cycle_(bench_cycle),
        bench_paging_(bench_paging) {
    setWindowTitle(QStringLiteral("qfterm - 量化金融终端"));
    resize(1280, 760);

    // 顶栏与图表放中央列；两侧 dock 结构不动。
    auto* central = new QWidget(this);
    setCentralWidget(central);
    auto* column = new QVBoxLayout(central);
    column->setContentsMargins(0, 0, 0, 0);
    column->setSpacing(0);
    column->addWidget(buildTopBar(t_));
    chart_ = new CandleWidget(t_, central);
    column->addWidget(chart_, 1);

    // permanent widget 不会被 showMessage() 的临时提示覆盖，实时状态常驻。
    // 图标只在异常时出现（§6.7），颜色由 QSS 的 state 属性驱动。
    feed_icon_ = new QLabel(statusBar());
    feed_icon_->setFixedSize(12, 28);
    feed_icon_->hide();
    statusBar()->addPermanentWidget(feed_icon_);
    live_status_ = new QLabel(QStringLiteral("feed=offline"), statusBar());
    live_status_->setObjectName(QStringLiteral("feedStatus"));
    live_status_->setProperty("state", QStringLiteral("warn"));
    statusBar()->addPermanentWidget(live_status_);

    auto* watch_dock = new QDockWidget(QStringLiteral("自选"), this);
    watch_dock->setObjectName(QStringLiteral("watchlistDock"));
    watch_list_ = new QListWidget(watch_dock);
    watch_list_->setAlternatingRowColors(true);
    watch_dock->setWidget(watch_list_);
    addDockWidget(Qt::LeftDockWidgetArea, watch_dock);

    auto* info_dock = new QDockWidget(QStringLiteral("视图"), this);
    info_dock->setObjectName(QStringLiteral("infoDock"));
    auto* info_panel = new QWidget(info_dock);
    auto* info_layout = new QVBoxLayout(info_panel);
    timeframe_combo_ = new QComboBox(info_panel);
    info_label_ = new QLabel(info_panel);
    info_label_->setWordWrap(true);
    info_layout->addWidget(new QLabel(QStringLiteral("周期"), info_panel));
    info_layout->addWidget(timeframe_combo_);
    info_layout->addWidget(info_label_);
    auto* hint = new QLabel(QStringLiteral("滚轮缩放 · 拖拽平移 · 双击复位\n"
                                           "Home 最早 · End 最新 · 0 全览"),
                            info_panel);
    hint->setWordWrap(true);
    info_layout->addWidget(hint);
    info_layout->addStretch(1);
    info_dock->setWidget(info_panel);
    addDockWidget(Qt::RightDockWidgetArea, info_dock);

    // exe 同级目录将来在 Program Files 下不可写；QSettings 静默失败会让布局
    // 和当前合约都记不住，改用标准配置目录。
    const QString config_dir =
        QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation);
    QDir().mkpath(config_dir);
    settings_ = new QSettings(config_dir + QStringLiteral("/qfterm.ini"), QSettings::IniFormat,
                              this);
    restoreGeometry(settings_->value(QStringLiteral("mainWindow/geometry")).toByteArray());
    restoreState(settings_->value(QStringLiteral("mainWindow/state")).toByteArray(), 0);
    symbol_ = settings_->value(QStringLiteral("view/symbol"), QStringLiteral("")).toString();
    timeframe_ = settings_->value(QStringLiteral("view/timeframe"), QStringLiteral("1m")).toString();

    populate_watchlist();
    populate_timeframes();

    {
      const QSignalBlocker list_blocker(watch_list_);
      QListWidgetItem* selected = symbol_.isEmpty() ? nullptr : find_item(symbol_);
      if (!selected && watch_list_->count() > 0) selected = watch_list_->item(0);
      if (selected) {
        selected->setSelected(true);
        symbol_ = selected->text();
      }
    }

    if (live.enabled && !live.symbol.isEmpty()) {
      symbol_ = live.symbol;
      if (!instruments_.contains(symbol_)) {
        instruments_[symbol_] = Instrument{QStringLiteral("BINANCE"), QStringLiteral("实时行情")};
      }
      // 桥目前只聚合 1m；切到派生周期会让末根更新落不到当前视图上。
      timeframe_ = QStringLiteral("1m");
      const QSignalBlocker combo_blocker(timeframe_combo_);
      const int index = timeframe_combo_->findText(timeframe_);
      if (index >= 0) {
        timeframe_combo_->setCurrentIndex(index);
      } else {
        // 空数据湖里没有 1m 可选，也要让下拉框与当前视图一致。
        timeframe_combo_->insertItem(0, timeframe_);
        timeframe_combo_->setCurrentIndex(0);
      }
    }

    connect(watch_list_, &QListWidget::currentItemChanged, this, [this](QListWidgetItem* current,
                                                                         QListWidgetItem*) {
      if (!current || current->text() == symbol_) return;
      stop_live_if_mismatched(QStringLiteral("合约"));
      symbol_ = current->text();
      load_symbol(false, 0);
    });
    connect(timeframe_combo_, &QComboBox::currentTextChanged, this, [this](const QString& text) {
      if (text == timeframe_) return;
      stop_live_if_mismatched(QStringLiteral("周期"));
      timeframe_ = text;
      load_symbol(false, 0);
    });
    watcher_ = new QFutureWatcher<SharedBarsResult>(this);
    connect(watcher_, &QFutureWatcher<SharedBarsResult>::finished, this,
            [this]() { on_load_finished(); });
    chart_->setPagingThreshold(page_size_);
    chart_->setEarlierBarsCallback(
        [this](qft::storage::TimestampNs before_ns) { load_symbol(true, before_ns); });

    // --bench 需要同步、可复现的计时，避开线程池调度噪声。
    if (bench_paging_) {
      // 真实 GUI（非离屏）：由 main() 在 show() 后调用 run_paging_benchmark。
    } else if (bench_lod_) {
      load_lod_benchmark();
    } else if (bench_mode_) {
      if (bench_cycle_) {
        for (const QString& tf : {QStringLiteral("1m"), QStringLiteral("5m"),
                                  QStringLiteral("15m"), QStringLiteral("1h")}) {
          timeframe_ = tf;
          load_symbol_sync();
        }
      } else {
        load_symbol_sync();
      }
    } else {
      load_symbol(false, 0);
    }

    if (live.enabled) start_live(live.ws_base, data_root);
  }

  // 顶栏：视觉令牌全部来自 ThemeTokens；搜索/命令面板属 P1，先只放工作区与连接态。
  QWidget* buildTopBar(const ThemeTokens& t) {
    auto* bar = new QWidget(this);
    bar->setObjectName(QStringLiteral("topBar"));
    bar->setFixedHeight(44);
    auto* layout = new QHBoxLayout(bar);
    layout->setContentsMargins(12, 0, 12, 0);
    layout->setSpacing(10);

    auto* logo = new QLabel(QStringLiteral("q"), bar);
    logo->setObjectName(QStringLiteral("logo"));
    logo->setFixedSize(20, 20);
    logo->setAlignment(Qt::AlignCenter);
    layout->addWidget(logo);

    auto* workspace = new QLabel(QStringLiteral("日内交易"), bar);
    workspace->setProperty("role", QStringLiteral("text2"));
    layout->addWidget(workspace);
    layout->addStretch(1);

    auto* feed = new QLabel(QStringLiteral("BINANCE / CTP"), bar);
    feed->setObjectName(QStringLiteral("pill"));
    feed->setFixedHeight(22);
    layout->addWidget(feed);

    auto* conn = new QLabel(bar);
    conn->setFixedSize(12, 12);
    conn->setPixmap(qft::ui::renderPixmap(QStringLiteral("connection"), t.down, 12,
                                          devicePixelRatioF()));
    layout->addWidget(conn);

    for (const char* name : {"refresh", "settings"}) {
      auto* button = new QToolButton(bar);
      button->setIcon(qft::ui::icon(QString::fromUtf8(name), t.text2, 16));
      button->setToolTip(QString::fromUtf8(name));
      button->setFixedSize(24, 24);
      button->setCursor(Qt::PointingHandCursor);
      button->setProperty("flat", true);
      layout->addWidget(button);
    }
    return bar;
  }

  void set_bench_symbol(const QString& symbol) { symbol_ = symbol; }

  void start_live(const std::string& ws_base, const std::filesystem::path& data_root) {
    qft::market::BinanceConfig config;
    config.symbol = symbol_.toStdString();
    if (!ws_base.empty()) config.base_url = ws_base;
    // 端口实例由桥持有：局部构造会在退出 start_live() 时析构并断开连接。
    bridge_ = new LiveFeedBridge(std::make_unique<qft::market::BinancePort>(config), this);
    bridge_->set_symbol(symbol_);
    bridge_->set_gap_log_dir(data_root / "gaps" / "binance");
    connect(bridge_, &LiveFeedBridge::barUpdated, this, &MainWindow::on_live_bar);
    connect(bridge_, &LiveFeedBridge::gapAdded, this, &MainWindow::on_live_gap);
    connect(bridge_, &LiveFeedBridge::errorOccurred, this, [this](const QString& message) {
      statusBar()->showMessage(message, 8000);
    });
    auto started = bridge_->start();
    if (!started) {
      live_status_->setText(QStringLiteral("feed=启动失败"));
      statusBar()->showMessage(QStringLiteral("实时行情启动失败：%1")
                                   .arg(QString::fromStdString(started.error().message)), 8000);
      return;
    }
    msgs_timer_.start();  // msgs/s 用相邻采样的 msgs_total 差值算，端口字段恒为 0
    last_msgs_total_ = bridge_->stats().msgs_total;
    last_msgs_elapsed_ms_ = 0;
    live_status_timer_ = new QTimer(this);
    connect(live_status_timer_, &QTimer::timeout, this, &MainWindow::update_live_status);
    live_status_timer_->start(500);
    statusBar()->showMessage(QStringLiteral("实时行情已连接 %1").arg(symbol_), 4000);
  }

  // 桥只订阅 start_live() 时的合约与 1m 周期。视图切走后继续推旧数据会画错图，
  // 宁可显式停流（末根已落盘），也不能假装新视图是实时的。
  void stop_live_if_mismatched(const QString& reason) {
    if (!bridge_ || !bridge_->running()) return;
    bridge_->stop();
    statusBar()->showMessage(
        QStringLiteral("切换%1后已停止实时行情（末根已收口）").arg(reason), 5000);
  }

  void on_live_bar(const qft::storage::BarRow& bar) { chart_->updateLastBar(bar); }

  void on_live_gap(qint64 start_ns, qint64 end_ns) {
    chart_->addGap(start_ns, end_ns);
    statusBar()->showMessage(QStringLiteral("行情缺口 %1 ~ %2，图上已标注")
                                 .arg(start_ns)
                                 .arg(end_ns), 6000);
  }

  void update_live_status() {
    if (!bridge_) return;
    const auto stats = bridge_->stats();
    const qint64 elapsed = msgs_timer_.elapsed();
    const double dt = static_cast<double>(elapsed - last_msgs_elapsed_ms_) / 1000.0;
    if (dt > 0.05) {
      msgs_per_sec_ =
          static_cast<double>(stats.msgs_total - last_msgs_total_) / dt;
      last_msgs_total_ = stats.msgs_total;
      last_msgs_elapsed_ms_ = elapsed;
    }
    const double latency = bridge_->latency_ms();
    if (latency > 0) {
      latencies_.push_back(latency);
      if (latencies_.size() > 100) latencies_.pop_front();
    }
    double p99 = latency;
    if (!latencies_.empty()) {
      std::vector<double> sorted(latencies_.begin(), latencies_.end());
      std::sort(sorted.begin(), sorted.end());
      p99 = sorted[std::min<std::size_t>(sorted.size() - 1,
                                          sorted.size() * 99 / 100)];
    }
    // p99 > 1s 黄、> 5s 红（与 market-data.md §8.3 一致）。
    // 颜色只由主题 QSS 的 state 属性驱动，业务代码不写内联样式。
    const QString state = p99 > 5000.0 ? QStringLiteral("bad")
                        : (p99 > 1000.0 ? QStringLiteral("warn") : QStringLiteral("ok"));
    if (live_status_->property("state").toString() != state) {
      live_status_->setProperty("state", state);
      live_status_->style()->unpolish(live_status_);
      live_status_->style()->polish(live_status_);
      live_status_->update();
      if (state == QStringLiteral("ok")) {
        feed_icon_->hide();  // 正常态只留文字（§6.7）
      } else {
        const bool bad = state == QStringLiteral("bad");
        feed_icon_->setPixmap(qft::ui::renderPixmap(
            bad ? QStringLiteral("failure") : QStringLiteral("warning"),
            bad ? t_.danger : t_.warn, 12, devicePixelRatioF()));
        feed_icon_->show();
      }
    }
    live_status_->setText(
        QStringLiteral("feed=%1  延迟=%2ms p99=%3ms  msgs/s=%4  丢弃=%5  重连=%6  缺口=%7")
            .arg(QString::fromLatin1(qft::market::feed_state_name(bridge_->state())))
            .arg(latency, 0, 'f', 0)
            .arg(p99, 0, 'f', 0)
            .arg(msgs_per_sec_, 0, 'f', 0)
            .arg(bridge_->dropped_ticks())
            .arg(stats.reconnect_count)
            .arg(bridge_->gap_count()));
  }

  // 真实 GUI 翻页基准：show() 之后调用。加载 100 万根，先画最近一页，
  // 再连续把更早的页接到前面（模拟拖到最左），逐次记录 prepend 与整帧耗时。
  void run_paging_benchmark() {
    qft::storage::RecentBarsOptions options;
    options.data_root = data_root_;
    options.exchange = exchange_for(symbol_).toStdString();
    options.symbol = symbol_.toStdString();
    options.timeframe = "1m";
    options.limit = 1000000;
    const auto loaded = qft::storage::load_recent_bars(options);
    if (!loaded || loaded->size() < 20000) {
      std::cerr << "BENCH-PAGING failed: need >= 20000 bars, got "
                << (loaded ? loaded->size() : 0) << '\n';
      return;
    }
    std::vector<qft::storage::BarRow> all = std::move(*loaded);
    const std::size_t page = 5000;
    // 首屏：最近一页。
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
    if (bridge_) bridge_->stop();  // 停端口 + 排空队列 + 吐末根，避免实时数据丢在内存里
    QMainWindow::closeEvent(event);
  }

 private:
  struct Instrument {
    QString exchange;
    QString name;
  };

  QListWidgetItem* find_item(const QString& symbol) const {
    const auto matches = watch_list_->findItems(symbol, Qt::MatchExactly);
    return matches.isEmpty() ? nullptr : matches.first();
  }

  void populate_watchlist() {
    QSet<QString> seen;
    const auto instruments = qft::storage::load_instruments(data_root_);
    if (instruments) {
      for (const auto& row : *instruments) {
        const QString symbol = QString::fromStdString(row.symbol);
        if (symbol.isEmpty() || seen.contains(symbol)) continue;
        seen.insert(symbol);
        instruments_[symbol] =
            Instrument{QString::fromStdString(row.exchange), QString::fromStdString(row.name)};
        watch_list_->addItem(new QListWidgetItem(symbol));
      }
    }
    if (watch_list_->count() == 0) {
      // 参考数据未导入时仍要有图可看：Python 基准数据集 + 常见国内合约。
      for (const char* fallback : {"BTCUSDT", "rb2601", "IF2601", "cu2601"}) {
        const QString symbol = QString::fromLatin1(fallback);
        if (seen.contains(symbol)) continue;
        seen.insert(symbol);
        instruments_[symbol] = Instrument{symbol == QStringLiteral("BTCUSDT")
                                              ? QStringLiteral("BINANCE")
                                              : QStringLiteral("SHFE"),
                                          QStringLiteral("未导入合约元数据")};
        watch_list_->addItem(new QListWidgetItem(symbol));
      }
    }
    if (!symbol_.isEmpty() && !seen.contains(symbol_)) {
      instruments_[symbol_] = Instrument{QStringLiteral("SHFE"), QStringLiteral("上次查看")};
      watch_list_->addItem(new QListWidgetItem(symbol_));
    }
  }

  void populate_timeframes() {
    stored_timeframes_.clear();
    for (const auto& tf : qft::storage::list_bar_timeframes(data_root_)) {
      stored_timeframes_.insert(QString::fromStdString(tf));
    }
    const auto timeframes = available_timeframes(data_root_);
    const QSignalBlocker blocker(timeframe_combo_);
    timeframe_combo_->clear();
    if (timeframes.empty()) {
      timeframe_combo_->addItem(timeframe_);
      return;
    }
    for (const auto& tf : timeframes) timeframe_combo_->addItem(tf);
    const int index = timeframe_combo_->findText(timeframe_);
    timeframe_combo_->setCurrentIndex(index < 0 ? 0 : index);
    timeframe_ = timeframe_combo_->currentText();
  }

  QString exchange_for(const QString& symbol) const {
    const auto it = instruments_.find(symbol);
    if (it != instruments_.end() && !it->second.exchange.isEmpty()) return it->second.exchange;
    return symbol == QStringLiteral("BTCUSDT") ? QStringLiteral("BINANCE") : QStringLiteral("SHFE");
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
    info_label_->setText(QStringLiteral("加载中…"));
    statusBar()->showMessage(QStringLiteral("加载 %1 %2 …").arg(symbol_, timeframe_));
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
        info_label_->setText(QStringLiteral("向前翻页失败：%1").arg(detail));
        statusBar()->showMessage(QStringLiteral("向前翻页失败：%1").arg(detail));
      } else {
        info_label_->setText(QStringLiteral("无数据：%1 %2\n%3")
                                 .arg(symbol_, timeframe_, detail));
        statusBar()->showMessage(QStringLiteral("无数据：%1 %2").arg(symbol_, timeframe_));
        chart_->setBars({});
      }
      return;
    }
    const auto count = result->value().size();
    if (earlier_page && count == 0) {
      // 已到最早端：保留当前图，复位标记以便用户再次拖动时仍可重试。
      chart_->resetEarlierRequest();
      info_label_->setText(QStringLiteral("%1 %2：已到数据最早端").arg(symbol_, timeframe_));
      statusBar()->showMessage(QStringLiteral("已到数据最早端"));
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
    const QString summary = QStringLiteral("%1  %2（%3）\n%4 根，加载 %5 ms\n最近 %6 根可见")
                                .arg(symbol_, timeframe_, source)
                                .arg(count)
                                .arg(elapsed_ms)
                                .arg(chart_->visibleCount());
    info_label_->setText(summary);
    setWindowTitle(QStringLiteral("qfterm - %1 %2").arg(symbol_, timeframe_));
    statusBar()->showMessage(QStringLiteral("%1 %2：%3 根，加载 %4 ms")
                                 .arg(symbol_, timeframe_)
                                 .arg(count)
                                 .arg(elapsed_ms));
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
  CandleWidget* chart_ = nullptr;
  QListWidget* watch_list_ = nullptr;
  QComboBox* timeframe_combo_ = nullptr;
  QLabel* info_label_ = nullptr;
  QLabel* live_status_ = nullptr;
  QLabel* feed_icon_ = nullptr;
  QTimer* live_status_timer_ = nullptr;
  LiveFeedBridge* bridge_ = nullptr;  // QObject 子对象，由 Qt 析构
  std::deque<double> latencies_;
  QElapsedTimer msgs_timer_;
  std::uint64_t last_msgs_total_ = 0;
  qint64 last_msgs_elapsed_ms_ = 0;
  double msgs_per_sec_ = 0.0;
  QFutureWatcher<SharedBarsResult>* watcher_ = nullptr;
  QuerySpec pending_spec_;
  std::map<std::string, std::vector<qft::storage::BarRow>> bar_cache_;
  QSet<QString> stored_timeframes_;
  qint64 load_elapsed_ms_ = 0;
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

  const auto config_result = qft::core::load_config("config/config.toml");
  const qft::core::Config defaults{};
  const auto& config = config_result ? config_result.value() : defaults;
  qft::core::init_log(config.logging.dir, config.logging.level);
  qft::core::log_info(std::string{"qfterm "} + std::string{qft::core::kVersion} + " started");

  MainWindow window{std::filesystem::path{config.general.data_dir}, bench_mode, bench_lod,
                     bench_cycle, bench_paging, live, theme};
  if ((bench_paging || bench_lod || bench_cycle) && option_value("--symbol", "").size() > 0) {
    window.set_bench_symbol(QString::fromStdString(option_value("--symbol", "")));
  }
  if (bench_paging) {
    // 真实 GUI：窗口必须 show() 且进入事件循环后才是有效绘制路径。
    window.show();
    QCoreApplication::processEvents();
    window.run_paging_benchmark();
  } else if (bench_mode) {
    qft::core::shutdown_log();
    return 0;
  } else {
    window.show();
  }

  const int exit_code = bench_paging ? 0 : app.exec();
  qft::core::shutdown_log();
  return exit_code;
}
