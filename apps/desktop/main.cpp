#include "candle_widget.hpp"

#include <QApplication>
#include <QCloseEvent>
#include <QComboBox>
#include <QDockWidget>
#include <QElapsedTimer>
#include <QHeaderView>
#include <QItemSelectionModel>
#include <QLabel>
#include <QListWidget>
#include <QMainWindow>
#include <QSettings>
#include <QSet>
#include <QSignalBlocker>
#include <QStatusBar>
#include <QVBoxLayout>
#include <QWidget>

#include <qft/core/config.hpp>
#include <qft/core/log.hpp>
#include <qft/core/version.hpp>
#include <qft/storage/bar_store.hpp>
#include <qft/storage/reference_data.hpp>

#include <algorithm>
#include <filesystem>
#include <iostream>
#include <map>
#include <string>
#include <vector>

namespace {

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
    timeframe_combo_->addItems({QStringLiteral("1m"), QStringLiteral("5m"), QStringLiteral("1d")});
    info_label_ = new QLabel(info_panel);
    info_label_->setWordWrap(true);
    info_layout->addWidget(new QLabel(QStringLiteral("周期"), info_panel));
    info_layout->addWidget(timeframe_combo_);
    info_layout->addWidget(info_label_);
    info_layout->addStretch(1);
    info_dock->setWidget(info_panel);
    addDockWidget(Qt::RightDockWidgetArea, info_dock);

    settings_ = new QSettings(
        QString::fromUtf8((std::filesystem::path(QCoreApplication::applicationDirPath().toStdString()) /
                           "qfterm.ini").string()),
        QSettings::IniFormat, this);
    restoreGeometry(settings_->value(QStringLiteral("mainWindow/geometry")).toByteArray());
    restoreState(settings_->value(QStringLiteral("mainWindow/state")).toByteArray(), 0);
    symbol_ = settings_->value(QStringLiteral("view/symbol"), QStringLiteral("")).toString();
    timeframe_ = settings_->value(QStringLiteral("view/timeframe"), QStringLiteral("1m")).toString();

    populate_watchlist();
    {
      const QSignalBlocker time_blocker(timeframe_combo_);
      const int index = timeframe_combo_->findText(timeframe_);
      timeframe_combo_->setCurrentIndex(index < 0 ? 0 : index);
      timeframe_ = timeframe_combo_->currentText();
    }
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
      load_symbol();
    });
    connect(timeframe_combo_, &QComboBox::currentTextChanged, this, [this](const QString& text) {
      if (text == timeframe_) return;
      timeframe_ = text;
      load_symbol();
    });

    load_symbol();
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

  QString exchange_for(const QString& symbol) const {
    const auto it = instruments_.find(symbol);
    if (it != instruments_.end() && !it->second.exchange.isEmpty()) return it->second.exchange;
    return symbol == QStringLiteral("BTCUSDT") ? QStringLiteral("BINANCE") : QStringLiteral("SHFE");
  }

  void load_symbol() {
    if (symbol_.isEmpty()) return;
    qft::storage::RecentBarsOptions options;
    options.data_root = data_root_;
    options.timeframe = timeframe_.toStdString();
    options.exchange = exchange_for(symbol_).toStdString();
    options.symbol = symbol_.toStdString();
    options.limit = 1000;

    QElapsedTimer timer;
    timer.start();
    auto loaded = qft::storage::load_recent_bars(options);
    const auto elapsed_ms = timer.elapsed();
    if (!loaded) {
      statusBar()->showMessage(QStringLiteral("加载失败：") +
                               QString::fromStdString(loaded.error().message));
      info_label_->setText(QStringLiteral("加载失败：\n") +
                           QString::fromStdString(loaded.error().message));
      chart_->setBars({});
      return;
    }
    const auto count = loaded->size();
    chart_->setBars(std::move(*loaded));
    const QString summary = QStringLiteral("%1  %2\n%3 根，加载 %4 ms\n最近 %5 根可见")
                                .arg(symbol_, timeframe_)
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
  QSettings* settings_ = nullptr;
  CandleWidget* chart_ = nullptr;
  QListWidget* watch_list_ = nullptr;
  QComboBox* timeframe_combo_ = nullptr;
  QLabel* info_label_ = nullptr;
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
