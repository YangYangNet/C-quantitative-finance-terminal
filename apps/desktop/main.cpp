#include "candle_widget.hpp"

#include <QApplication>
#include <QCloseEvent>
#include <QComboBox>
#include <QCoreApplication>
#include <QDir>
#include <QDockWidget>
#include <QElapsedTimer>
#include <QFuture>
#include <QFutureWatcher>
#include <QHeaderView>
#include <QItemSelectionModel>
#include <QLabel>
#include <QListWidget>
#include <QMainWindow>
#include <QSettings>
#include <QSet>
#include <QSignalBlocker>
#include <QStandardPaths>
#include <QStatusBar>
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
  MainWindow(const std::filesystem::path& data_root, bool bench_mode, QWidget* parent = nullptr)
      : QMainWindow(parent), data_root_(data_root), bench_mode_(bench_mode) {
    setWindowTitle(QStringLiteral("qfterm - 量化金融终端"));
    resize(1280, 760);

    chart_ = new CandleWidget(this);
    setCentralWidget(chart_);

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

    connect(watch_list_, &QListWidget::currentItemChanged, this, [this](QListWidgetItem* current,
                                                                         QListWidgetItem*) {
      if (!current || current->text() == symbol_) return;
      symbol_ = current->text();
      load_symbol(false, 0);
    });
    connect(timeframe_combo_, &QComboBox::currentTextChanged, this, [this](const QString& text) {
      if (text == timeframe_) return;
      timeframe_ = text;
      load_symbol(false, 0);
    });
    watcher_ = new QFutureWatcher<SharedBarsResult>(this);
    connect(watcher_, &QFutureWatcher<SharedBarsResult>::finished, this,
            [this]() { on_load_finished(); });
    chart_->setEarlierBarsCallback(
        [this](qft::storage::TimestampNs before_ns) { load_symbol(true, before_ns); });

    // --bench 需要同步、可复现的计时，避开线程池调度噪声。
    if (bench_mode_) {
      load_symbol_sync();
    } else {
      load_symbol(false, 0);
    }
  }

  void closeEvent(QCloseEvent* event) override {
    settings_->setValue(QStringLiteral("mainWindow/geometry"), saveGeometry());
    settings_->setValue(QStringLiteral("mainWindow/state"), saveState());
    settings_->setValue(QStringLiteral("view/symbol"), symbol_);
    settings_->setValue(QStringLiteral("view/timeframe"), timeframe_);
    settings_->sync();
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
    spec.use_aggregated = tf != "1m";
    if (spec.use_aggregated) {
      spec.aggregated.data_root = data_root_;
      spec.aggregated.exchange = exchange;
      spec.aggregated.symbol = symbol;
      spec.aggregated.timeframe = tf;
      spec.aggregated.limit = page_size_;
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

  void load_symbol(bool earlier_page, qft::storage::TimestampNs before_ns) {
    if (symbol_.isEmpty()) return;
    const auto spec = make_query(before_ns);
    chart_->setLoading(true);
    info_label_->setText(QStringLiteral("加载中…"));
    statusBar()->showMessage(QStringLiteral("加载 %1 %2 …").arg(symbol_, timeframe_));
    // 新请求作废旧 watcher 的回调；旧 lambda 即使还在线程池里跑，结果也会被丢弃。
    QObject::disconnect(watcher_, nullptr, this, nullptr);
    watcher_->cancel();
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
    QElapsedTimer timer;
    timer.start();
    const auto result = fetch_bars(spec);
    apply_result(result, timer.elapsed(), false);
  }

  void on_load_finished(bool earlier_page = false) {
    if (watcher_->future().isCanceled()) return;
    chart_->setLoading(false);
    const auto result = watcher_->future().result();
    apply_result(result, load_elapsed_ms_, earlier_page);
  }

  void apply_result(const SharedBarsResult& result, qint64 elapsed_ms, bool earlier_page) {
    if (!result || !*result) {
      const QString detail = result ? QString::fromStdString(result->error().message)
                                    : QStringLiteral("未知错误");
      info_label_->setText(QStringLiteral("无数据：%1 %2\n%3")
                               .arg(symbol_, timeframe_, detail));
      statusBar()->showMessage(QStringLiteral("无数据：%1 %2").arg(symbol_, timeframe_));
      chart_->setBars({});
      return;
    }
    const auto count = result->value().size();
    if (earlier_page && count == 0) return;  // 已经到数据最早端，保持当前视窗
    if (earlier_page) {
      chart_->prependBars(std::move(result->value()));
    } else {
      chart_->setBars(std::move(result->value()));
    }
    const QString source = timeframe_ == QStringLiteral("1m")
                               ? QStringLiteral("数据湖")
                               : QStringLiteral("1m 聚合");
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
  bool bench_mode_ = false;
  std::size_t page_size_ = 5000;  // 首屏多取几页，拖到最左再继续向前翻页
  QSettings* settings_ = nullptr;
  CandleWidget* chart_ = nullptr;
  QListWidget* watch_list_ = nullptr;
  QComboBox* timeframe_combo_ = nullptr;
  QLabel* info_label_ = nullptr;
  QFutureWatcher<SharedBarsResult>* watcher_ = nullptr;
  qint64 load_elapsed_ms_ = 0;
  QString symbol_;
  QString timeframe_ = QStringLiteral("1m");
  std::map<QString, Instrument> instruments_;
};

}  // namespace

int main(int argc, char* argv[]) {
  QApplication app(argc, argv);
  QCoreApplication::setOrganizationName(QStringLiteral("qfterm"));
  QCoreApplication::setApplicationName(QStringLiteral("qfterm"));

  const bool bench_mode = [&]() {
    for (int i = 1; i < argc; ++i) {
      if (std::string{argv[i]} == "--bench") return true;
    }
    return false;
  }();

  const auto config_result = qft::core::load_config("config/config.toml");
  const qft::core::Config defaults{};
  const auto& config = config_result ? config_result.value() : defaults;
  qft::core::init_log(config.logging.dir, config.logging.level);
  qft::core::log_info(std::string{"qfterm "} + std::string{qft::core::kVersion} + " started");

  MainWindow window{std::filesystem::path{config.general.data_dir}, bench_mode};
  if (bench_mode) {
    qft::core::shutdown_log();
    return 0;
  }
  window.show();

  const int exit_code = app.exec();
  qft::core::shutdown_log();
  return exit_code;
}
