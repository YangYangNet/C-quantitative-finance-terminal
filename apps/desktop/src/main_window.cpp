#include "main_window.hpp"

#include <QAbstractButton>
#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QCloseEvent>
#include <QColor>
#include <QComboBox>
#include <QDateTime>
#include <QDialog>
#include <QDir>
#include <QDockWidget>
#include <QDragEnterEvent>
#include <QDragMoveEvent>
#include <QDropEvent>
#include <QFile>
#include <QFileInfo>
#include <QFormLayout>
#include <QFrame>
#include <QGridLayout>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QInputDialog>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QKeySequence>
#include <QLabel>
#include <QLineEdit>
#include <QMouseEvent>
#include <QPlainTextEdit>
#include <QPalette>
#include <QPushButton>
#include <QResizeEvent>
#include <QScrollArea>
#include <QSettings>
#include <QShortcut>
#include <QSignalBlocker>
#include <QSplitter>
#include <QStatusBar>
#include <QStyleHints>
#include <QTabWidget>
#include <QTableWidget>
#include <QTimeZone>
#include <QTimer>
#include <QToolBar>
#include <QVBoxLayout>
#include <QWidget>

#include <algorithm>
#include <cmath>
#include <utility>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <psapi.h>
#endif

#include "equity_curve.hpp"
#include "icons.hpp"
#include "instrument_picker.hpp"
#include "personal_center.hpp"
#include "qft/core/decimal.hpp"
#include "qft/market/instrument.hpp"
#include "qft/market/types.hpp"
#include "qft/strategy/params.hpp"
#include "qft/strategy/strategy.hpp"
#include "toast.hpp"

namespace {

QString fmt_dec(qint64 raw, int decimals = 2) {
  return QString::fromStdString(qft::core::Decimal::from_raw(raw).to_string(decimals));
}

QString insert_thousands(const QString& text) {
  bool negative = text.startsWith('-');
  const QString body = negative ? text.mid(1) : text;
  const int dot = body.indexOf('.');
  const QString int_part = dot < 0 ? body : body.left(dot);
  const QString frac_part = dot < 0 ? QString() : body.mid(dot);
  QString out;
  for (int i = 0; i < int_part.size(); ++i) {
    if (i > 0 && (int_part.size() - i) % 3 == 0) out += ',';
    out += int_part.at(i);
  }
  return (negative ? QStringLiteral("-") : QString()) + out + frac_part;
}

QString fmt_time(qint64 ts_ns) {
  const qint64 secs = ts_ns / 1'000'000'000LL;
  return QDateTime::fromSecsSinceEpoch(secs, QTimeZone::UTC).addSecs(8 * 3600).toString("HH:mm:ss");
}

QTableWidget* make_table(const QStringList& headers) {
  auto* table = new QTableWidget(0, static_cast<int>(headers.size()));
  table->setHorizontalHeaderLabels(headers);
  table->setEditTriggers(QAbstractItemView::NoEditTriggers);
  table->setSelectionBehavior(QAbstractItemView::SelectRows);
  table->setSelectionMode(QAbstractItemView::SingleSelection);
  table->setAlternatingRowColors(true);
  table->verticalHeader()->setVisible(false);
  table->verticalHeader()->setDefaultSectionSize(22);
  table->horizontalHeader()->setStretchLastSection(true);
  table->setShowGrid(false);
  return table;
}

void set_row(QTableWidget* table, int row, const QStringList& cols) {
  for (int c = 0; c < cols.size(); ++c) {
    auto* item = new QTableWidgetItem(cols[c]);
    if (c > 0) item->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
    table->setItem(row, c, item);
  }
}

void prepend_row(QTableWidget* table, const QStringList& cols, int max_rows = 800) {
  table->insertRow(0);
  set_row(table, 0, cols);
  if (table->rowCount() > max_rows) table->removeRow(table->rowCount() - 1);
}

QStringList find_cols(const QTableWidget* table, int row) {
  QStringList out;
  for (int c = 0; c < table->columnCount(); ++c) {
    out << (table->item(row, c) ? table->item(row, c)->text() : QString());
  }
  return out;
}

// 自选表：支持内部拖拽排序（仅重排行，不拖入外部文件）。
class ReorderTable : public QTableWidget {
 public:
  std::function<void(int, int)> on_row_moved;

 protected:
  void mousePressEvent(QMouseEvent* e) override {
    press_row_ = rowAt(e->position().toPoint().y());
    QTableWidget::mousePressEvent(e);
  }
  void dragEnterEvent(QDragEnterEvent* e) override {
    if (e->source() == this) e->acceptProposedAction();
  }
  void dragMoveEvent(QDragMoveEvent* e) override {
    if (e->source() == this) e->acceptProposedAction();
  }
  void dropEvent(QDropEvent* e) override {
    if (e->source() != this) {
      e->ignore();
      return;
    }
    int to = rowAt(e->position().toPoint().y());
    if (to < 0) to = rowCount() - 1;
    e->acceptProposedAction();
    const int from = press_row_;
    press_row_ = -1;
    if (from >= 0 && to >= 0 && from != to && on_row_moved) on_row_moved(from, to);
  }
  void mouseReleaseEvent(QMouseEvent* e) override {
    QTableWidget::mouseReleaseEvent(e);
    press_row_ = -1;
  }

 private:
  int press_row_{-1};
};

QJsonObject read_json_object(const QString& path) {
  QFile f(path);
  if (!f.open(QIODevice::ReadOnly)) return {};
  const QJsonDocument doc = QJsonDocument::fromJson(f.readAll());
  return doc.isObject() ? doc.object() : QJsonObject{};
}

}  // namespace

MainWindow::MainWindow(QString data_root, QWidget* parent)
    : QMainWindow(parent), data_root_(std::move(data_root)) {
  setWindowTitle("QFT · 虚拟资金决策沙盒（真实价格 / 虚拟资金 / 不进市场）");
  resize(1440, 900);
  setMinimumSize(1100, 700);
  setDockNestingEnabled(false);

  qft::strategy::register_builtin_strategies();
  load_groups();

  // 载入合约元数据（名称、复权因子）；缺失时仍可打开界面并给出明确提示。
  auto reg = qft::market::InstrumentRegistry::load_csv("config/instruments.csv");
  if (reg.has_value()) {
    for (const auto& [code, inst] : reg->all()) {
      instrument_names_.insert(QString::fromStdString(code), QString::fromStdString(inst.name));
      adjust_factors_.insert(QString::fromStdString(code), 1.0);
    }
  }

  load_session_settings();
  {
    QSettings s;
    theme_mode_ = s.value("ui/themeMode", s.value("ui/dark", true).toBool() ? "dark" : "light")
                      .toString();
    if (theme_mode_ != "dark" && theme_mode_ != "light" && theme_mode_ != "system") {
      theme_mode_ = "dark";
    }
    dark_ = theme_mode_ == "system" ? system_prefers_dark() : theme_mode_ == "dark";
    const QString up = s.value("ui/up", "#e5484d").toString();
    const QString down = s.value("ui/down", "#30a46c").toString();
    up_color_ = QColor(up);
    down_color_ = QColor(down);
    flash_enabled_ = s.value("ui/flash", false).toBool();
    thousands_ = s.value("ui/thousands", true).toBool();
    gap_marker_ = s.value("ui/gapMarker", true).toBool();
  }
  connect(QGuiApplication::styleHints(), &QStyleHints::colorSchemeChanged, this,
          [this](Qt::ColorScheme) {
            if (theme_mode_ != "system") return;
            dark_ = system_prefers_dark();
            apply_theme(dark_);
          });

  // 顶栏工具条（不随 Dock 拖动）。
  top_toolbar_ = new QToolBar(this);
  top_toolbar_->setObjectName("topToolbar");
  top_toolbar_->setMovable(false);
  top_toolbar_->setFloatable(false);
  top_toolbar_->setContextMenuPolicy(Qt::PreventContextMenu);
  top_toolbar_->addWidget(build_top_bar());
  addToolBar(Qt::TopToolBarArea, top_toolbar_);

  // 中央：错误横幅 + 图表工具栏 + 自绘 K 线。
  auto* central = new QWidget(this);
  auto* root = new QVBoxLayout(central);
  root->setContentsMargins(0, 0, 0, 0);
  root->setSpacing(0);
  error_banner_ = build_error_banner();
  error_banner_->hide();
  root->addWidget(error_banner_);

  auto* chart_bar = new QWidget(central);
  chart_bar->setObjectName("chartBar");
  auto* cb_lay = new QHBoxLayout(chart_bar);
  cb_lay->setContentsMargins(10, 3, 10, 3);
  cb_lay->setSpacing(8);
  auto* tf_label = new QLabel("周期", chart_bar);
  tf_label->setObjectName("mutedNote");
  cb_lay->addWidget(tf_label);
  auto* chart_tf = new QComboBox(chart_bar);
  chart_tf->addItem("1 分钟", "m1");
  chart_tf->addItem("5 分钟", "m5");
  chart_tf->addItem("15 分钟", "m15");
  chart_tf->addItem("60 分钟", "h1");
  chart_tf->addItem("日线", "d1");
  if (timeframe_combo_ != nullptr) chart_tf->setCurrentIndex(std::max(0, timeframe_combo_->currentIndex()));
  cb_lay->addWidget(chart_tf);
  auto* ma_check = new QCheckBox("均线 MA5/MA20", chart_bar);
  ma_check->setChecked(true);
  auto* vol_check = new QCheckBox("成交量", chart_bar);
  vol_check->setChecked(true);
  auto* grid_check = new QCheckBox("网格", chart_bar);
  grid_check->setChecked(true);
  cb_lay->addWidget(ma_check);
  cb_lay->addWidget(vol_check);
  cb_lay->addWidget(grid_check);
  auto* adj_label = new QLabel("复权", chart_bar);
  adj_label->setObjectName("mutedNote");
  cb_lay->addWidget(adj_label);
  adjust_combo_ = new QComboBox(chart_bar);
  adjust_combo_->addItem("不复权");
  adjust_combo_->addItem("前复权");
  adjust_combo_->addItem("后复权");
  {
    QSettings s;
    const int idx = adjust_combo_->findText(s.value("chart/adjust", "不复权").toString());
    if (idx >= 0) adjust_combo_->setCurrentIndex(idx);
  }
  cb_lay->addWidget(adjust_combo_);
  cb_lay->addStretch(1);
  auto* shot_button = new QPushButton("截图", chart_bar);
  shot_button->setObjectName("ghostButton");
  shot_button->setIcon(make_line_icon("camera", up_color_ == QColor(0xe5, 0x48, 0x4d) ? QColor(0xd7, 0xdc, 0xe5) : QColor(0xd7, 0xdc, 0xe5)));
  icon_buttons_.push_back({shot_button, "camera"});
  cb_lay->addWidget(shot_button);
  root->addWidget(chart_bar);

  chart_ = new CandleChart(central);
  chart_->set_symbol("sh600519");
  chart_->set_timeframe(settings_.timeframe);
  chart_->set_show_gap(gap_marker_);
  root->addWidget(chart_, 1);
  setCentralWidget(central);

  watch_dock_ = new QDockWidget("自选", this);
  watch_dock_->setObjectName("watchDock");
  watch_dock_->setAllowedAreas(Qt::LeftDockWidgetArea | Qt::RightDockWidgetArea);
  watch_dock_->setWidget(build_watchlist());
  addDockWidget(Qt::LeftDockWidgetArea, watch_dock_);

  account_dock_ = new QDockWidget("虚拟账户与决策", this);
  account_dock_->setObjectName("accountDock");
  account_dock_->setAllowedAreas(Qt::LeftDockWidgetArea | Qt::RightDockWidgetArea);
  account_dock_->setWidget(build_right_panel());
  addDockWidget(Qt::RightDockWidgetArea, account_dock_);

  bottom_dock_ = new QDockWidget("决策与诊断", this);
  bottom_dock_->setObjectName("bottomDock");
  bottom_dock_->setAllowedAreas(Qt::BottomDockWidgetArea | Qt::TopDockWidgetArea);
  bottom_dock_->setWidget(build_bottom_tabs());
  addDockWidget(Qt::BottomDockWidgetArea, bottom_dock_);

  build_status_bar();
  apply_theme(dark_);

  // 中央图表工具栏事件。
  connect(chart_tf, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int idx) {
    if (timeframe_combo_ != nullptr && idx >= 0 && idx < timeframe_combo_->count()) {
      timeframe_combo_->setCurrentIndex(idx);
    }
  });
  if (timeframe_combo_ != nullptr) {
    connect(timeframe_combo_, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [chart_tf](int idx) {
      if (chart_tf->currentIndex() != idx) chart_tf->setCurrentIndex(idx);
    });
  }
  connect(ma_check, &QCheckBox::toggled, this, [this](bool on) { chart_->set_show_ma(on); });
  connect(vol_check, &QCheckBox::toggled, this, [this](bool on) { chart_->set_show_volume(on); });
  connect(grid_check, &QCheckBox::toggled, this, [this](bool on) { chart_->set_show_grid(on); });
  connect(adjust_combo_, &QComboBox::currentTextChanged, this, [this](const QString& mode) {
    chart_->set_adjust(mode, adjust_factors_.value(chart_->symbol(), 1.0));
  });
  connect(shot_button, &QPushButton::clicked, this, [this] { run_command("screenshot"); });

  connect(chart_, &CandleChart::markerClicked, this, &MainWindow::on_marker_clicked);
  connect(watch_tabs_, &QTabWidget::currentChanged, this, [this](int idx) {
    if (idx < 0 || idx >= group_order_.size()) return;
    current_group_ = group_order_[idx];
    save_groups();
    reload_watch_table();
  });
  connect(bottom_tabs_, &QTabWidget::currentChanged, this, [this](int) {
    if (bottom_tabs_->currentWidget() == experiment_panel_ && experiment_tab_dirty_) {
      reload_experiments();
    }
  });

  build_palette();
  register_commands();

  QStringList initial = all_symbols();
  if (initial.isEmpty()) initial << "sh600519" << "sz000001" << "sh000001";
  worker_ = new SandboxWorker(initial, data_root_);
  worker_->setStartupSettings(settings_);
  worker_->moveToThread(&thread_);
  connect(&thread_, &QThread::started, worker_, &SandboxWorker::begin);
  connect(this, &MainWindow::decisionRunningChanged, worker_, &SandboxWorker::setDecisionRunning,
          Qt::QueuedConnection);
  connect(this, &MainWindow::settingsChanged, worker_, &SandboxWorker::applySettings,
          Qt::QueuedConnection);
  connect(this, &MainWindow::symbolsChanged, worker_, &SandboxWorker::setSymbols,
          Qt::QueuedConnection);
  connect(this, &MainWindow::recordingChanged, worker_, &SandboxWorker::setRecording,
          Qt::QueuedConnection);
  connect(this, &MainWindow::detailRequested, worker_, &SandboxWorker::requestDecisionDetail,
          Qt::QueuedConnection);
  connect(worker_, &SandboxWorker::quoteEvent, this, &MainWindow::on_quote, Qt::QueuedConnection);
  connect(worker_, &SandboxWorker::barEvent, this, &MainWindow::on_bar, Qt::QueuedConnection);
  connect(worker_, &SandboxWorker::historyEvent, this, &MainWindow::on_history,
          Qt::QueuedConnection);
  connect(worker_, &SandboxWorker::decisionEvent, this, &MainWindow::on_decision,
          Qt::QueuedConnection);
  connect(worker_, &SandboxWorker::fillEvent, this, &MainWindow::on_fill, Qt::QueuedConnection);
  connect(worker_, &SandboxWorker::sampleEvent, this, &MainWindow::on_sample, Qt::QueuedConnection);
  connect(worker_, &SandboxWorker::accountEvent, this, &MainWindow::on_account,
          Qt::QueuedConnection);
  connect(worker_, &SandboxWorker::positionsEvent, this, &MainWindow::on_positions,
          Qt::QueuedConnection);
  connect(worker_, &SandboxWorker::statusEvent, this, &MainWindow::on_status,
          Qt::QueuedConnection);
  connect(worker_, &SandboxWorker::runtimeLog, this, &MainWindow::on_log, Qt::QueuedConnection);
  connect(worker_, &SandboxWorker::settingsApplied, this, &MainWindow::on_settings_applied,
          Qt::QueuedConnection);
  connect(worker_, &SandboxWorker::sessionReset, this, &MainWindow::on_session_reset,
          Qt::QueuedConnection);
  connect(worker_, &SandboxWorker::decisionDetail, this, &MainWindow::on_decision_detail,
          Qt::QueuedConnection);
  connect(worker_, &SandboxWorker::statsEvent, this, &MainWindow::on_stats, Qt::QueuedConnection);
  connect(worker_, &SandboxWorker::experimentArchived, this, &MainWindow::on_experiment_archived,
          Qt::QueuedConnection);
  thread_.start();

  load_ui_state();
  reload_experiments();

  const QString start_place = QSettings().value("ui/startPlace", "work_day").toString();
  if (start_place == "profile") {
    QTimer::singleShot(0, this, [this] { open_personal_center("overview"); });
  }
}

MainWindow::~MainWindow() {
  if (worker_) {
    QMetaObject::invokeMethod(worker_, "shutdown", Qt::BlockingQueuedConnection);
  }
  thread_.quit();
  thread_.wait();
  delete worker_;
}

// ---------------------------------------------------------------------------
// 顶栏、错误横幅与对话框

QWidget* MainWindow::build_top_bar() {
  auto* bar = new QWidget(this);
  bar->setObjectName("topBar");
  bar->setFixedHeight(52);
  auto* lay = new QHBoxLayout(bar);
  lay->setContentsMargins(14, 0, 10, 0);
  lay->setSpacing(10);

  auto* title = new QLabel("QFT 沙盒", bar);
  title->setObjectName("appTitle");
  lay->addWidget(title);

  auto* virtual_tag = new QLabel("虚拟资金 · 不进市场", bar);
  virtual_tag->setObjectName("virtualTag");
  lay->addWidget(virtual_tag);

  preset_combo_ = new QComboBox(bar);
  preset_combo_->addItems({"日内", "研究", "回放"});
  preset_combo_->setToolTip("工作区预置布局（Alt+1/2/3）");
  connect(preset_combo_, &QComboBox::currentTextChanged, this, [this](const QString& name) {
    apply_preset(name);
    QSettings s;
    s.setValue("layout/preset", name);
  });
  lay->addWidget(preset_combo_);
  lay->addStretch(1);

  live_label_ = new QLabel("连接真实行情中…", bar);
  live_label_->setObjectName("liveLabel");
  lay->addWidget(live_label_);

  command_button_ = new QPushButton("命令搜索", bar);
  command_button_->setObjectName("ghostButton");
  command_button_->setIconSize(QSize(16, 16));
  command_button_->setToolTip("Ctrl+K 打开命令面板");
  command_button_->setIcon(make_line_icon("command", QColor(0xd7, 0xdc, 0xe5)));
  icon_buttons_.push_back({command_button_, "command"});
  connect(command_button_, &QPushButton::clicked, this, [this] { open_palette(); });
  lay->addWidget(command_button_);

  theme_button_ = new QPushButton(bar);
  theme_button_->setObjectName("ghostButton");
  theme_button_->setFixedSize(32, 28);
  theme_button_->setIconSize(QSize(16, 16));
  theme_button_->setToolTip("切换深浅主题（Ctrl+T）");
  theme_button_->setIcon(make_line_icon("sun", QColor(0xd7, 0xdc, 0xe5)));
  icon_buttons_.push_back({theme_button_, "sun"});
  connect(theme_button_, &QPushButton::clicked, this, [this] { run_command("theme"); });
  lay->addWidget(theme_button_);

  settings_button_ = new QPushButton(bar);
  settings_button_->setObjectName("ghostButton");
  settings_button_->setFixedSize(32, 28);
  settings_button_->setIconSize(QSize(16, 16));
  settings_button_->setToolTip("图表与配色设置");
  settings_button_->setIcon(make_line_icon("settings", QColor(0xd7, 0xdc, 0xe5)));
  icon_buttons_.push_back({settings_button_, "settings"});
  connect(settings_button_, &QPushButton::clicked, this, [this] { open_chart_settings(); });
  lay->addWidget(settings_button_);

  avatar_button_ = new QPushButton("Q", bar);
  avatar_button_->setObjectName("avatarButton");
  avatar_button_->setFixedSize(30, 30);
  avatar_button_->setToolTip("个人中心（本地档案 / 偏好 / 数据存储）Ctrl+I");
  connect(avatar_button_, &QPushButton::clicked, this,
          [this] { open_personal_center("overview"); });
  lay->addWidget(avatar_button_);
  return bar;
}

QWidget* MainWindow::build_error_banner() {
  auto* banner = new QFrame(this);
  banner->setObjectName("errorBanner");
  auto* lay = new QHBoxLayout(banner);
  lay->setContentsMargins(12, 6, 12, 6);
  auto* icon = new QLabel("!", banner);
  icon->setObjectName("errorIcon");
  lay->addWidget(icon);
  error_label_ = new QLabel("", banner);
  error_label_->setObjectName("errorLabel");
  error_label_->setWordWrap(true);
  lay->addWidget(error_label_, 1);
  auto* retry = new QPushButton("重试", banner);
  retry->setObjectName("ghostButton");
  retry->setIcon(make_line_icon("refresh", QColor(0xd7, 0xdc, 0xe5)));
  icon_buttons_.push_back({retry, "refresh"});
  connect(retry, &QPushButton::clicked, this, [this] {
    QMetaObject::invokeMethod(worker_, "retryNow", Qt::QueuedConnection);
  });
  lay->addWidget(retry);
  auto* view_log = new QPushButton("查看日志", banner);
  view_log->setObjectName("ghostButton");
  connect(view_log, &QPushButton::clicked, this, [this] {
    bottom_dock_->show();
    bottom_tabs_->setCurrentWidget(log_panel_);
  });
  lay->addWidget(view_log);
  return banner;
}

// ---------------------------------------------------------------------------
// 左侧自选

QWidget* MainWindow::build_watchlist() {
  auto* panel = new QWidget(this);
  panel->setObjectName("sidePanel");
  panel->setMinimumWidth(210);
  auto* lay = new QVBoxLayout(panel);
  lay->setContentsMargins(0, 0, 0, 0);
  lay->setSpacing(0);

  auto* header = new QLabel("自选 · 真实快照", panel);
  header->setObjectName("panelHeader");
  lay->addWidget(header);

  watch_tabs_ = new QTabWidget(panel);
  watch_tabs_->setObjectName("watchTabs");
  watch_tabs_->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
  watch_tabs_->setMaximumHeight(34);
  lay->addWidget(watch_tabs_);

  auto* toolbar = new QWidget(panel);
  auto* tbl = new QHBoxLayout(toolbar);
  tbl->setContentsMargins(8, 4, 8, 4);
  tbl->setSpacing(4);
  auto* add_btn = new QPushButton(toolbar);
  add_btn->setObjectName("ghostButton");
  add_btn->setToolTip("添加合约到当前分组（Ctrl+N）");
  add_btn->setIcon(make_line_icon("plus", QColor(0xd7, 0xdc, 0xe5)));
  icon_buttons_.push_back({add_btn, "plus"});
  connect(add_btn, &QPushButton::clicked, this, [this] { open_symbol_picker(); });
  tbl->addWidget(add_btn);
  auto* remove_btn = new QPushButton(toolbar);
  remove_btn->setObjectName("ghostButton");
  remove_btn->setToolTip("移除选中的自选合约");
  remove_btn->setIcon(make_line_icon("trash", QColor(0xd7, 0xdc, 0xe5)));
  icon_buttons_.push_back({remove_btn, "trash"});
  connect(remove_btn, &QPushButton::clicked, this, [this] { remove_selected_symbol(); });
  tbl->addWidget(remove_btn);
  tbl->addStretch(1);
  auto* hint = new QLabel("拖动排序", toolbar);
  hint->setObjectName("mutedNote");
  tbl->addWidget(hint);
  lay->addWidget(toolbar);

  auto* table = new ReorderTable();
  watch_ = table;
  watch_->setColumnCount(4);
  watch_->setHorizontalHeaderLabels({"合约", "名称", "最新", "涨跌%"});
  watch_->setEditTriggers(QAbstractItemView::NoEditTriggers);
  watch_->setSelectionBehavior(QAbstractItemView::SelectRows);
  watch_->setSelectionMode(QAbstractItemView::SingleSelection);
  watch_->setAlternatingRowColors(true);
  watch_->verticalHeader()->setVisible(false);
  watch_->verticalHeader()->setDefaultSectionSize(24);
  watch_->setShowGrid(false);
  watch_->setDragEnabled(true);
  watch_->setAcceptDrops(true);
  watch_->setDropIndicatorShown(true);
  watch_->setDragDropMode(QAbstractItemView::DragDrop);
  watch_->setDefaultDropAction(Qt::MoveAction);
  watch_->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Fixed);
  watch_->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Stretch);
  watch_->horizontalHeader()->setSectionResizeMode(2, QHeaderView::Fixed);
  watch_->horizontalHeader()->setSectionResizeMode(3, QHeaderView::Fixed);
  watch_->setColumnWidth(0, 76);
  watch_->setColumnWidth(2, 64);
  watch_->setColumnWidth(3, 54);
  table->on_row_moved = [this](int from, int to) { move_symbol_row(from, to); };
  connect(watch_, &QTableWidget::currentCellChanged, this, [this](int, int, int, int) {
    on_watch_selected();
  });
  lay->addWidget(watch_, 1);

  watch_empty_note_ = new QLabel("当前分组暂无自选合约\n点击上方 + 添加已登记合约（合约元数据缺失会明确拒绝）",
                                 panel);
  watch_empty_note_->setObjectName("mutedNote");
  watch_empty_note_->setAlignment(Qt::AlignCenter);
  watch_empty_note_->setWordWrap(true);
  watch_empty_note_->setMinimumHeight(70);
  watch_empty_note_->hide();
  lay->addWidget(watch_empty_note_);

  account_summary_label_ = new QLabel("现金 -- · 权益 --", panel);
  account_summary_label_->setObjectName("mutedNote");
  account_summary_label_->setContentsMargins(10, 6, 10, 4);
  account_summary_label_->setWordWrap(true);
  lay->addWidget(account_summary_label_);

  auto* note = new QLabel("涨红跌绿（可配置）· 点击切换图表 · 拖拽排序并持久化\n不提供任何真实报单入口", panel);
  note->setObjectName("mutedNote");
  note->setWordWrap(true);
  note->setContentsMargins(10, 4, 10, 10);
  lay->addWidget(note);

  reload_watch_tabs();
  return panel;
}

void MainWindow::load_groups() {
  QSettings s;
  groups_.clear();
  group_order_.clear();
  const QString json = s.value("watch/groups").toString();
  if (!json.isEmpty()) {
    const QJsonDocument doc = QJsonDocument::fromJson(json.toUtf8());
    if (doc.isObject()) {
      const QJsonObject obj = doc.object();
      group_order_ = s.value("watch/group_order").toStringList();
      if (group_order_.isEmpty()) group_order_ = obj.keys();
      for (const QString& name : group_order_) {
        QStringList syms;
        for (const auto& v : obj.value(name).toArray()) syms << v.toString();
        groups_.insert(name, syms);
      }
    }
  }
  if (groups_.isEmpty()) {
    group_order_ = {"自选", "指数"};
    groups_.insert("自选", {"sh600519", "sz000001"});
    groups_.insert("指数", {"sh000001"});
  }
  current_group_ = s.value("watch/current_group", group_order_.value(0)).toString();
  if (!groups_.contains(current_group_)) current_group_ = group_order_.value(0);
}

void MainWindow::save_groups() {
  QJsonObject obj;
  for (const QString& g : group_order_) {
    QJsonArray arr;
    for (const QString& sym : groups_.value(g)) arr.push_back(sym);
    obj.insert(g, arr);
  }
  QSettings s;
  s.setValue("watch/groups",
             QString::fromUtf8(QJsonDocument(obj).toJson(QJsonDocument::Compact)));
  s.setValue("watch/group_order", group_order_);
  s.setValue("watch/current_group", current_group_);
}

QStringList MainWindow::all_symbols() const {
  QStringList out;
  for (const QString& g : group_order_) {
    for (const QString& sym : groups_.value(g)) {
      if (!out.contains(sym)) out.push_back(sym);
    }
  }
  return out;
}

const QString& MainWindow::current_group() const { return current_group_; }

void MainWindow::reload_watch_tabs() {
  if (watch_tabs_ == nullptr) return;
  const int keep = std::max(0, static_cast<int>(group_order_.indexOf(current_group_)));
  watch_tabs_->blockSignals(true);
  while (watch_tabs_->count() > 0) {
    QWidget* w = watch_tabs_->widget(0);
    watch_tabs_->removeTab(0);
    if (w) w->deleteLater();
  }
  for (const QString& g : group_order_) {
    auto* page = new QWidget(watch_tabs_);
    watch_tabs_->addTab(page, QString("%1 (%2)").arg(g).arg(groups_.value(g).size()));
  }
  watch_tabs_->setCurrentIndex(std::min(keep, watch_tabs_->count() - 1));
  watch_tabs_->blockSignals(false);
  reload_watch_table();
}

void MainWindow::reload_watch_table() {
  if (watch_ == nullptr) return;
  watch_row_.clear();
  watch_->blockSignals(true);
  watch_->setRowCount(0);
  const QStringList syms = groups_.value(current_group_);
  for (int i = 0; i < syms.size(); ++i) {
    const QString sym = syms[i];
    watch_row_.insert(sym, i);
    watch_->insertRow(i);
    set_row(watch_, i, {sym, instrument_names_.value(sym, "（元数据缺失）"), "--", "--"});
  }
  watch_->blockSignals(false);
  const bool empty = syms.isEmpty();
  watch_->setVisible(!empty);
  watch_empty_note_->setVisible(empty);
  recolor_watch();
}

void MainWindow::recolor_watch() {
  if (watch_ == nullptr) return;
  const QColor neutral = dark_ ? QColor(0xd7, 0xdc, 0xe5) : QColor(0x1f, 0x24, 0x30);
  for (auto it = watch_row_.constBegin(); it != watch_row_.constEnd(); ++it) {
    const QString sym = it.key();
    const int row = it.value();
    auto* name_item = watch_->item(row, 1);
    auto* last_item = watch_->item(row, 2);
    auto* pct_item = watch_->item(row, 3);
    if (name_item) name_item->setForeground(neutral);
    if (last_item) last_item->setForeground(neutral);
    if (pct_item) pct_item->setForeground(neutral);
    if (!last_price_.contains(sym)) continue;
    const qint64 last = last_price_.value(sym);
    const qint64 base = prev_close_.value(sym, 0);
    const QColor color = (base > 0 && last >= base) ? up_color_ : down_color_;
    if (last_item) {
      last_item->setText(fmt_dec(last));
      last_item->setForeground(color);
    }
    if (pct_item && base > 0) {
      const double change = (static_cast<double>(last) - static_cast<double>(base)) /
                            static_cast<double>(base) * 100.0;
      pct_item->setText(QString("%1%2%").arg(change >= 0 ? "+" : "").arg(change, 0, 'f', 2));
      pct_item->setForeground(color);
    }
  }
}

void MainWindow::add_symbol_to_group(const QString& raw) {
  const QString sym = QString::fromStdString(qft::market::normalize_symbol(raw.toStdString()));
  if (sym.isEmpty()) {
    toast("合约代码非法：" + raw);
    return;
  }
  if (!instrument_names_.contains(sym)) {
    toast("合约元数据缺失：" + sym + "（不猜默认值，请先登记 config/instruments.csv）");
    append_log("添加自选失败：合约元数据缺失 " + sym);
    return;
  }
  if (groups_[current_group_].contains(sym)) {
    toast("合约已在当前分组中：" + sym);
    return;
  }
  groups_[current_group_].push_back(sym);
  save_groups();
  reload_watch_tabs();
  sync_worker_symbols();
  select_symbol(sym);
}

void MainWindow::open_symbol_picker() {
  auto reg = qft::market::InstrumentRegistry::load_csv("config/instruments.csv");
  if (!reg.has_value()) {
    toast("合约元数据加载失败：" + QString::fromStdString(reg.error().message));
    append_log("添加自选失败：无法读取合约元数据");
    return;
  }
  std::vector<qft::market::Instrument> items;
  items.reserve(reg->size());
  for (const auto& [code, inst] : reg->all()) items.push_back(inst);

  InstrumentPickerDialog dlg(std::move(items), groups_.value(current_group_), current_group_,
                             this);
  if (dlg.exec() != QDialog::Accepted) return;
  const QStringList picked = dlg.selected_symbols();
  if (picked.isEmpty()) return;

  int added = 0;
  for (const auto& sym : picked) {
    if (groups_[current_group_].contains(sym)) continue;
    if (!instrument_names_.contains(sym)) {
      append_log("添加自选忽略未登记合约: " + sym);
      continue;
    }
    groups_[current_group_].push_back(sym);
    ++added;
  }
  if (added == 0) {
    toast("所选合约均已在当前分组中");
    return;
  }
  save_groups();
  reload_watch_tabs();
  sync_worker_symbols();
  select_symbol(picked.last());
  toast(QString("已添加 %1 只合约到「%2」").arg(added).arg(current_group_));
  append_log(QString("自选新增 %1 只到「%2」: %3")
                 .arg(added)
                 .arg(current_group_, picked.join(", ")));
}

void MainWindow::remove_selected_symbol() {
  const int row = watch_->currentRow();
  if (row < 0) return;
  const QString sym = watch_->item(row, 0) ? watch_->item(row, 0)->text() : QString();
  if (sym.isEmpty()) return;
  if (all_symbols().size() <= 1) {
    toast("至少保留一个自选合约");
    return;
  }
  groups_[current_group_].removeAll(sym);
  save_groups();
  reload_watch_tabs();
  sync_worker_symbols();
}

void MainWindow::move_symbol_row(int from, int to) {
  QStringList& list = groups_[current_group_];
  if (from < 0 || from >= list.size() || to < 0 || to >= list.size() || from == to) return;
  const QString sym = list.takeAt(from);
  list.insert(to, sym);
  save_groups();
  reload_watch_tabs();
  for (int i = 0; i < watch_->rowCount(); ++i) {
    if (watch_->item(i, 0) && watch_->item(i, 0)->text() == sym) {
      watch_->setCurrentCell(i, 0);
      break;
    }
  }
}

void MainWindow::sync_worker_symbols() { emit symbolsChanged(all_symbols()); }

void MainWindow::on_watch_selected() {
  const int row = watch_->currentRow();
  if (row < 0) return;
  auto* item = watch_->item(row, 0);
  if (!item) return;
  select_symbol(item->text());
}

void MainWindow::select_symbol(const QString& symbol) {
  if (symbol.isEmpty() || chart_ == nullptr) return;
  // 必要时切换分组标签。
  for (int i = 0; i < group_order_.size(); ++i) {
    if (groups_.value(group_order_[i]).contains(symbol)) {
      if (group_order_[i] != current_group_) {
        current_group_ = group_order_[i];
        save_groups();
        reload_watch_tabs();
        watch_tabs_->setCurrentIndex(i);
      }
      break;
    }
  }
  for (int row = 0; row < watch_->rowCount(); ++row) {
    if (watch_->item(row, 0) && watch_->item(row, 0)->text() == symbol) {
      watch_->blockSignals(true);
      watch_->setCurrentCell(row, 0);
      watch_->blockSignals(false);
      break;
    }
  }
  chart_->set_symbol(symbol);
  chart_->set_adjust(adjust_combo_ ? adjust_combo_->currentText() : QStringLiteral("不复权"),
                     adjust_factors_.value(symbol, 1.0));
  QSettings s;
  s.setValue("watch/symbol", symbol);
}

// ---------------------------------------------------------------------------
// 右侧虚拟账户与实验设置（可滚动）

QWidget* MainWindow::build_right_panel() {
  auto* scroll = new QScrollArea(this);
  scroll->setObjectName("rightScroll");
  scroll->setWidgetResizable(true);
  scroll->setFrameShape(QFrame::NoFrame);
  scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);

  auto* panel = new QWidget(scroll);
  panel->setObjectName("sidePanel");
  panel->setMinimumWidth(300);
  auto* lay = new QVBoxLayout(panel);
  lay->setContentsMargins(12, 8, 12, 10);
  lay->setSpacing(5);

  auto* header = new QLabel("虚拟账户与决策", panel);
  header->setObjectName("panelHeader");
  lay->addWidget(header);

  auto* bank = new QLabel("虚拟 · 不进市场", panel);
  bank->setObjectName("virtualTag");
  bank->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Preferred);
  lay->addWidget(bank);

  running_button_ = new QPushButton("开始决策", panel);
  running_button_->setObjectName("primaryButton");
  running_button_->setIcon(make_line_icon("play", QColor(0xff, 0xff, 0xff)));
  icon_buttons_.push_back({running_button_, "play"});
  connect(running_button_, &QPushButton::clicked, this, &MainWindow::on_toggle_running);
  lay->addWidget(running_button_);

  decision_state_label_ = new QLabel("决策：未开始 · 持仓继续盯市", panel);
  decision_state_label_->setObjectName("stateLabel");
  lay->addWidget(decision_state_label_);

  auto add_kv = [&](const QString& key) {
    auto* row = new QWidget(panel);
    auto* hl = new QHBoxLayout(row);
    hl->setContentsMargins(0, 0, 0, 0);
    auto* k = new QLabel(key, row);
    k->setObjectName("mutedNote");
    auto* v = new QLabel("--", row);
    v->setObjectName("valueLabel");
    v->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    hl->addWidget(k);
    hl->addStretch(1);
    hl->addWidget(v);
    lay->addWidget(row);
    return v;
  };
  cash_label_ = add_kv("可用现金");
  realized_label_ = add_kv("已实现盈亏");
  unrealized_label_ = add_kv("未实现盈亏");
  equity_label_ = add_kv("总权益");
  samples_label_ = add_kv("抛出样本");

  equity_curve_ = new EquityCurve(panel);
  lay->addWidget(equity_curve_);

  model_label_ = new QLabel("模型 --", panel);
  model_label_->setObjectName("mutedNote");
  model_label_->setWordWrap(true);
  lay->addWidget(model_label_);

  auto* settings_title = new QLabel("实验设置（应用后归档上一轮并重启；重启前需确认）", panel);
  settings_title->setObjectName("mutedNote");
  settings_title->setWordWrap(true);
  lay->addWidget(settings_title);

  auto* form = new QWidget(panel);
  auto* gl = new QGridLayout(form);
  gl->setContentsMargins(0, 0, 0, 0);
  gl->setHorizontalSpacing(4);
  gl->setVerticalSpacing(4);
  auto muted = [&](const QString& text) {
    auto* label = new QLabel(text, form);
    label->setObjectName("mutedNote");
    return label;
  };
  auto field = [&](const QString& value) {
    auto* edit = new QLineEdit(value, form);
    edit->setObjectName("inputField");
    edit->setFixedHeight(22);
    return edit;
  };

  int r = 0;
  gl->addWidget(muted("模型"), r, 0);
  model_combo_ = new QComboBox(form);
  for (const auto& name : qft::strategy::StrategyRegistry::instance().names()) {
    model_combo_->addItem(QString::fromStdString(name));
  }
  if (model_combo_->findText(settings_.model) >= 0) model_combo_->setCurrentText(settings_.model);
  else if (model_combo_->count() > 0) settings_.model = model_combo_->currentText();
  gl->addWidget(model_combo_, r, 1, 1, 3);
  ++r;

  gl->addWidget(muted("周期"), r, 0);
  timeframe_combo_ = new QComboBox(form);
  timeframe_combo_->addItem("1 分钟", "m1");
  timeframe_combo_->addItem("5 分钟", "m5");
  timeframe_combo_->addItem("15 分钟", "m15");
  timeframe_combo_->addItem("60 分钟", "h1");
  timeframe_combo_->addItem("日线", "d1");
  for (int i = 0; i < timeframe_combo_->count(); ++i) {
    if (timeframe_combo_->itemData(i).toString() == settings_.timeframe) {
      timeframe_combo_->setCurrentIndex(i);
      break;
    }
  }
  gl->addWidget(timeframe_combo_, r, 1);
  gl->addWidget(muted("成交价规则"), r, 2);
  pricing_combo_ = new QComboBox(form);
  pricing_combo_->addItem("下一笔行情", "next_quote");
  pricing_combo_->addItem("下一根开盘", "next_bar_open");
  pricing_combo_->addItem("限价触发", "limit");
  for (int i = 0; i < pricing_combo_->count(); ++i) {
    if (pricing_combo_->itemData(i).toString() == settings_.pricing) {
      pricing_combo_->setCurrentIndex(i);
      break;
    }
  }
  gl->addWidget(pricing_combo_, r, 3);
  ++r;

  cash_edit_ = field(settings_.cash);
  min_fee_edit_ = field(settings_.min_fee);
  slippage_edit_ = field(QString::number(settings_.slippage_bps));
  fee_edit_ = field(QString::number(settings_.fee_bps));
  volume_cap_edit_ = field(QString::number(settings_.max_volume_ratio_bps));
  gl->addWidget(muted("初始资金"), r, 0);
  gl->addWidget(cash_edit_, r, 1, 1, 3);
  ++r;
  gl->addWidget(muted("最小手续费"), r, 0);
  gl->addWidget(min_fee_edit_, r, 1);
  gl->addWidget(muted("成交量上限bp"), r, 2);
  gl->addWidget(volume_cap_edit_, r, 3);
  ++r;
  gl->addWidget(muted("滑点bp"), r, 0);
  gl->addWidget(slippage_edit_, r, 1);
  gl->addWidget(muted("手续费bp"), r, 2);
  gl->addWidget(fee_edit_, r, 3);
  ++r;
  lay->addWidget(form);

  auto* params_title = new QLabel("模型参数（来自参数 schema）", panel);
  params_title->setObjectName("mutedNote");
  lay->addWidget(params_title);
  param_host_ = new QWidget(panel);
  param_form_ = new QFormLayout(param_host_);
  param_form_->setContentsMargins(0, 0, 0, 0);
  param_form_->setHorizontalSpacing(6);
  param_form_->setVerticalSpacing(4);
  lay->addWidget(param_host_);
  rebuild_param_form(settings_.model);

  apply_button_ = new QPushButton("应用设置并重开", panel);
  apply_button_->setObjectName("ghostButton");
  apply_button_->setIcon(make_line_icon("refresh", QColor(0xd7, 0xdc, 0xe5)));
  icon_buttons_.push_back({apply_button_, "refresh"});
  connect(apply_button_, &QPushButton::clicked, this, &MainWindow::on_apply_settings);
  lay->addWidget(apply_button_);

  connect(model_combo_, &QComboBox::currentTextChanged, this,
          [this](const QString& model) { rebuild_param_form(model); });

  auto* reason_title = new QLabel("最近一次决策（点击图表 B/S 标记或双击决策行查看完整记录）", panel);
  reason_title->setObjectName("mutedNote");
  reason_title->setWordWrap(true);
  lay->addWidget(reason_title);

  latest_reason_label_ = new QLabel("暂无决策（等待真实 Bar 预热）", panel);
  latest_reason_label_->setObjectName("reasonLabel");
  latest_reason_label_->setWordWrap(true);
  latest_reason_label_->setAlignment(Qt::AlignTop | Qt::AlignLeft);
  latest_reason_label_->setMinimumHeight(48);
  lay->addWidget(latest_reason_label_);
  lay->addStretch(1);

  scroll->setWidget(panel);
  return scroll;
}

void MainWindow::rebuild_param_form(const QString& model) {
  if (param_form_ == nullptr) return;
  while (param_form_->rowCount() > 0) {
    QLayoutItem* item = param_form_->takeAt(0);
    if (item->widget()) item->widget()->deleteLater();
    delete item;
  }
  param_edits_.clear();
  auto strat = qft::strategy::StrategyRegistry::instance().create(model.toStdString());
  if (!strat) return;
  for (const auto& spec : strat->schema().specs()) {
    const QString key = QString::fromStdString(spec.name);
    QString value = QString::fromStdString(spec.default_value);
    if (settings_.model == model && settings_.params.contains(key)) {
      value = settings_.params.value(key);
    }
    auto* edit = new QLineEdit(value, param_host_);
    edit->setObjectName("inputField");
    edit->setFixedHeight(22);
    edit->setToolTip(QString::fromStdString(spec.description));
    param_form_->addRow(key, edit);
    param_edits_.insert(key, edit);
  }
}

SettingsRequest MainWindow::collect_settings() const {
  SettingsRequest req;
  req.model = model_combo_->currentText();
  req.cash = cash_edit_->text().trimmed();
  req.min_fee = min_fee_edit_->text().trimmed();
  bool ok1 = false, ok2 = false, ok3 = false;
  req.slippage_bps = slippage_edit_->text().trimmed().toLongLong(&ok1);
  req.fee_bps = fee_edit_->text().trimmed().toLongLong(&ok2);
  req.max_volume_ratio_bps = volume_cap_edit_->text().trimmed().toLongLong(&ok3);
  if (!ok1 || !ok2 || !ok3) {
    req.slippage_bps = -1;
  }
  req.pricing = pricing_combo_->currentData().toString();
  req.timeframe = timeframe_combo_->currentData().toString();
  for (auto it = param_edits_.constBegin(); it != param_edits_.constEnd(); ++it) {
    req.params.insert(it.key(), it.value()->text().trimmed());
  }
  req.enforce_lot_size = settings_.enforce_lot_size;
  req.t_plus_one = settings_.t_plus_one;
  req.price_limit = settings_.price_limit;
  return req;
}

QString MainWindow::assumption_summary() const {
  return QString("滑点%1bp/费%2bp/量上限%3bp/%4")
      .arg(settings_.slippage_bps)
      .arg(settings_.fee_bps)
      .arg(settings_.max_volume_ratio_bps)
      .arg(settings_.pricing);
}

void MainWindow::on_apply_settings() {
  const SettingsRequest req = collect_settings();
  if (req.slippage_bps < 0 || req.fee_bps < 0 || req.max_volume_ratio_bps < 0) {
    toast("设置非法：滑点/手续费/成交量上限必须是非负整数");
    append_log("设置非法：滑点/手续费/成交量上限必须是非负整数");
    return;
  }
  if (!qft::core::Decimal::parse(req.cash.toStdString()).has_value() ||
      !qft::core::Decimal::parse(req.min_fee.toStdString()).has_value()) {
    toast("设置非法：初始资金与最小手续费必须是合法定点数");
    append_log("设置非法：初始资金/最小手续费不是合法定点数");
    return;
  }
  if (req.model.isEmpty()) {
    toast("设置非法：未选择模型");
    return;
  }
  bool confirmed = false;
  const QString text = QInputDialog::getText(
      this, "确认重置沙盒",
      "将归档当前轮并按新设置重启沙盒（停止决策期间不补算）。\n请输入 RESET 确认：",
      QLineEdit::Normal, QString(), &confirmed);
  if (!confirmed || text.trimmed() != "RESET") {
    append_log("已取消应用设置（未输入 RESET 确认）");
    return;
  }
  settings_ = req;
  chart_->set_timeframe(req.timeframe);
  settings_.params = req.params;
  emit settingsChanged(req);
  save_session_settings();
}

void MainWindow::save_session_settings() {
  QJsonObject params;
  for (auto it = settings_.params.constBegin(); it != settings_.params.constEnd(); ++it) {
    params.insert(it.key(), it.value());
  }
  QSettings s;
  s.setValue("settings/model", settings_.model);
  s.setValue("settings/cash", settings_.cash);
  s.setValue("settings/min_fee", settings_.min_fee);
  s.setValue("settings/slippage", settings_.slippage_bps);
  s.setValue("settings/fee", settings_.fee_bps);
  s.setValue("settings/volume_cap", settings_.max_volume_ratio_bps);
  s.setValue("settings/pricing", settings_.pricing);
  s.setValue("settings/timeframe", settings_.timeframe);
  s.setValue("settings/rules_lot", settings_.enforce_lot_size);
  s.setValue("settings/rules_t1", settings_.t_plus_one);
  s.setValue("settings/rules_limit", settings_.price_limit);
  s.setValue("settings/params", QString::fromUtf8(QJsonDocument(params).toJson(QJsonDocument::Compact)));
}

void MainWindow::load_session_settings() {
  settings_ = SettingsRequest{};
  QSettings s;
  settings_.model = s.value("settings/model", "ma_cross").toString();
  settings_.cash = s.value("settings/cash", "10000000.00").toString();
  settings_.min_fee = s.value("settings/min_fee", "0.00").toString();
  settings_.slippage_bps = s.value("settings/slippage", 2).toLongLong();
  settings_.fee_bps = s.value("settings/fee", 3).toLongLong();
  settings_.max_volume_ratio_bps = s.value("settings/volume_cap", 0).toLongLong();
  settings_.pricing = s.value("settings/pricing", "next_quote").toString();
  settings_.timeframe = s.value("settings/timeframe", "m1").toString();
  settings_.enforce_lot_size = s.value("settings/rules_lot", true).toBool();
  settings_.t_plus_one = s.value("settings/rules_t1", true).toBool();
  settings_.price_limit = s.value("settings/rules_limit", true).toBool();

  const QString pjson = s.value("settings/params", "").toString();
  if (!pjson.isEmpty()) {
    const QJsonObject obj = QJsonDocument::fromJson(pjson.toUtf8()).object();
    for (auto it = obj.constBegin(); it != obj.constEnd(); ++it) {
      settings_.params.insert(it.key(), it.value().toString());
    }
  }
  if (settings_.params.isEmpty()) {
    auto strat = qft::strategy::StrategyRegistry::instance().create(settings_.model.toStdString());
    if (!strat) {
      settings_.model = "ma_cross";
      strat = qft::strategy::StrategyRegistry::instance().create("ma_cross");
    }
    if (strat) {
      for (const auto& spec : strat->schema().specs()) {
        settings_.params.insert(QString::fromStdString(spec.name),
                                QString::fromStdString(spec.default_value));
      }
    }
  }
}

void MainWindow::on_settings_applied(const QString& summary) {
  if (model_label_) model_label_->setText(summary);
  append_log("设置已应用: " + summary);
  save_session_settings();
  chart_->set_timeframe(settings_.timeframe);
  chart_->set_adjust(adjust_combo_ ? adjust_combo_->currentText() : QStringLiteral("不复权"),
                     adjust_factors_.value(chart_->symbol(), 1.0));
  if (personal_center_) personal_center_->set_defaults(settings_);
}

void MainWindow::on_session_reset() {
  decision_table_->setRowCount(0);
  fill_table_->setRowCount(0);
  sample_table_->setRowCount(0);
  position_table_->setRowCount(0);
  chart_->reset_session();
  equity_curve_->clear();
  bar_count_ = 0;
  flagged_count_ = 0;
  gap_count_ = 0;
  status_flag_label_->setText("标记 0");
  status_gap_label_->setText("缺口 0");
  append_log("沙盒已按新设置重启（停机期间不补算，旧轮已归档）");
}

void MainWindow::on_toggle_running() {
  running_ = !running_;
  running_button_->setText(running_ ? "停止决策" : "开始决策");
  running_button_->setIcon(make_line_icon(running_ ? "stop" : "play", QColor(0xff, 0xff, 0xff)));
  decision_state_label_->setText(running_ ? "决策：运行中" : "决策：已停止 · 持仓继续盯市");
  emit decisionRunningChanged(running_);
}

// ---------------------------------------------------------------------------
// 底部面板

QWidget* MainWindow::make_table_panel(QTableWidget* table, const QString& filter_placeholder,
                                      QLineEdit** filter_out, QLineEdit** search_out,
                                      bool with_search) {
  auto* panel = new QWidget(this);
  auto* lay = new QVBoxLayout(panel);
  lay->setContentsMargins(0, 0, 0, 0);
  lay->setSpacing(0);
  auto* bar = new QWidget(panel);
  auto* hl = new QHBoxLayout(bar);
  hl->setContentsMargins(8, 4, 8, 4);
  hl->setSpacing(6);
  auto* filter = new QLineEdit(bar);
  filter->setObjectName("inputField");
  filter->setPlaceholderText(filter_placeholder);
  filter->setClearButtonEnabled(true);
  filter->setMaximumWidth(280);
  hl->addWidget(filter);
  if (filter_out) *filter_out = filter;
  connect(filter, &QLineEdit::textChanged, this,
          [this, table](const QString& text) { filter_table(table, text); });

  if (with_search) {
    auto* search = new QLineEdit(bar);
    search->setObjectName("inputField");
    search->setPlaceholderText("按 decision_id 检索完整链路 ⏎");
    search->setMaximumWidth(240);
    hl->addWidget(search);
    if (search_out) *search_out = search;
    connect(search, &QLineEdit::returnPressed, this, [this, search] {
      const QString id = search->text().trimmed();
      if (!id.isEmpty()) emit detailRequested(id);
    });
  }
  hl->addStretch(1);
  auto* copy = new QPushButton("复制选中", bar);
  copy->setObjectName("ghostButton");
  copy->setIcon(make_line_icon("copy", QColor(0xd7, 0xdc, 0xe5)));
  icon_buttons_.push_back({copy, "copy"});
  connect(copy, &QPushButton::clicked, this, [this, table] { copy_selected(table); });
  hl->addWidget(copy);
  lay->addWidget(bar);
  lay->addWidget(table, 1);
  return panel;
}

QWidget* MainWindow::build_bottom_tabs() {
  bottom_tabs_ = new QTabWidget(this);
  bottom_tabs_->setObjectName("bottomTabs");
  bottom_tabs_->setMinimumHeight(180);

  decision_table_ = make_table({"决策 ID", "时间", "合约", "动作", "数量", "模型", "样本", "理由"});
  fill_table_ = make_table({"决策 ID", "时间", "合约", "动作", "数量", "成交价", "费用", "盈亏"});
  sample_table_ = make_table(
      {"样本 ID", "决策 ID", "时间", "合约", "数量", "成交价", "已实现盈亏", "成交假设", "理由"});
  position_table_ = make_table({"合约", "数量", "成本", "最新", "未实现盈亏"});
  log_table_ = make_table({"时间", "运行日志"});
  experiment_table_ = make_table({"实验 ID", "可比键", "模型/版本", "参数", "初始资金", "成交假设",
                                  "交易/样本", "已实现盈亏", "样本外结论", "可比性"});

  decision_panel_ =
      make_table_panel(decision_table_, "过滤：合约/动作/模型/理由/样本", &decision_filter_,
                       &decision_search_, true);
  fill_panel_ = make_table_panel(fill_table_, "过滤：合约/动作/决策 ID", &fill_filter_, nullptr, false);
  sample_panel_ =
      make_table_panel(sample_table_, "过滤：样本/决策/合约/理由", &sample_filter_, nullptr, false);
  position_panel_ = new QWidget(this);
  {
    auto* lay = new QVBoxLayout(position_panel_);
    lay->setContentsMargins(0, 0, 0, 0);
    lay->addWidget(position_table_);
  }
  log_panel_ = make_table_panel(log_table_, "过滤日志文本", &log_filter_, nullptr, false);

  // 实验对比与评估：上表下详情；不排序、不排名，假设不同标注不可直接比较。
  experiment_panel_ = new QWidget(this);
  {
    auto* lay = new QVBoxLayout(experiment_panel_);
    lay->setContentsMargins(0, 0, 0, 0);
    lay->setSpacing(0);
    auto* bar = new QWidget(experiment_panel_);
    auto* hl = new QHBoxLayout(bar);
    hl->setContentsMargins(8, 4, 8, 4);
    auto* hint = new QLabel(
        "并排列出实验档案；假设/数据/初始资金不同的实验标注「不可直接比较」，不做收益排名", bar);
    hint->setObjectName("mutedNote");
    hl->addWidget(hint, 1);
    auto* refresh = new QPushButton("刷新", bar);
    refresh->setObjectName("ghostButton");
    refresh->setIcon(make_line_icon("refresh", QColor(0xd7, 0xdc, 0xe5)));
    icon_buttons_.push_back({refresh, "refresh"});
    connect(refresh, &QPushButton::clicked, this, [this] { reload_experiments(); });
    hl->addWidget(refresh);
    lay->addWidget(bar);
    auto* split = new QSplitter(Qt::Vertical, experiment_panel_);
    split->addWidget(experiment_table_);
    experiment_detail_ = new QPlainTextEdit(split);
    experiment_detail_->setReadOnly(true);
    experiment_detail_->setPlaceholderText(
        "选择一轮实验查看数据快照、假设、模型版本、参数与样本外结论。\n"
        "不显著的实验会明确显示「本轮无有效 edge」；未运行研究层的实验显示未评估。");
    split->addWidget(experiment_detail_);
    split->setSizes({220, 150});
    lay->addWidget(split, 1);
    connect(experiment_table_, &QTableWidget::currentCellChanged, this,
            [this](int, int, int, int) { update_experiment_detail(); });
  }

  bottom_tabs_->addTab(decision_panel_, "决策日志");
  bottom_tabs_->addTab(fill_panel_, "虚拟成交");
  bottom_tabs_->addTab(sample_panel_, "训练样本");
  bottom_tabs_->addTab(position_panel_, "持仓");
  bottom_tabs_->addTab(experiment_panel_, "实验对比");
  bottom_tabs_->addTab(log_panel_, "运行日志");

  connect(decision_table_, &QTableWidget::cellDoubleClicked, this, [this](int row, int) {
    if (auto* item = decision_table_->item(row, 0)) emit detailRequested(item->text());
  });
  return bottom_tabs_;
}

void MainWindow::filter_table(QTableWidget* table, const QString& text) {
  if (table == nullptr) return;
  const QString needle = text.trimmed().toLower();
  for (int r = 0; r < table->rowCount(); ++r) {
    bool match = needle.isEmpty();
    if (!match) {
      for (int c = 0; c < table->columnCount(); ++c) {
        auto* item = table->item(r, c);
        if (item && item->text().toLower().contains(needle)) {
          match = true;
          break;
        }
      }
    }
    table->setRowHidden(r, !match);
  }
}

void MainWindow::copy_selected(QTableWidget* table) {
  if (table == nullptr) return;
  const int row = table->currentRow();
  if (row < 0) return;
  QApplication::clipboard()->setText(find_cols(table, row).join('\t'));
}

// ---------------------------------------------------------------------------
// 状态栏、主题、图标

void MainWindow::build_status_bar() {
  auto* bar = statusBar();
  bar->setObjectName("statusBar");
  auto* note = new QLabel("仅显示真实行情与虚拟结果", bar);
  note->setObjectName("mutedNote");
  bar->addWidget(note, 1);
  status_queue_label_ = new QLabel("队列 0", bar);
  status_gap_label_ = new QLabel("缺口 0", bar);
  status_flag_label_ = new QLabel("标记 0", bar);
  status_record_label_ = new QLabel("录制 关", bar);
  status_fps_label_ = new QLabel("FPS --", bar);
  status_mem_label_ = new QLabel("内存 -- MB", bar);
  status_clock_label_ = new QLabel("时钟 --:--:--", bar);
  for (QLabel* l : {status_queue_label_, status_gap_label_, status_flag_label_,
                    status_record_label_, status_fps_label_, status_mem_label_,
                    status_clock_label_}) {
    bar->addPermanentWidget(l);
  }
  stats_timer_ = new QTimer(this);
  connect(stats_timer_, &QTimer::timeout, this, [this] {
    const double fps = chart_ ? chart_->fps() : 0.0;
    status_fps_label_->setText(fps > 0.5 ? QString("FPS %1").arg(fps, 0, 'f', 0) : "FPS --");
#ifdef _WIN32
    PROCESS_MEMORY_COUNTERS pmc{};
    if (GetProcessMemoryInfo(GetCurrentProcess(), &pmc, sizeof(pmc))) {
      status_mem_label_->setText(
          QString("内存 %1 MB").arg(static_cast<double>(pmc.WorkingSetSize) / (1024.0 * 1024.0), 0,
                                     'f', 0));
    }
#endif
  });
  stats_timer_->start(1000);
}

void MainWindow::toast(const QString& text) {
  if (toast_host_ == nullptr) {
    toast_host_ = new ToastHost(this);
  }
  toast_host_->toast(text, true);
}

void MainWindow::apply_theme(bool dark) {
  const QString qss =
      dark ? QStringLiteral(
                 "QMainWindow,QWidget{background:#12151b;color:#d7dce5;font-family:'Microsoft YaHei UI','Segoe UI';font-size:12px;}"
                 "QToolBar#topToolbar{background:#161a22;border:0;border-bottom:1px solid #222731;padding:0;spacing:0;}"
                 "#topBar{background:#161a22;}"
                 "#chartBar{background:#161a22;border-bottom:1px solid #222731;}"
                 "#appTitle{font-size:15px;font-weight:600;color:#e8edf5;}"
                 "#virtualTag{background:#3a2420;color:#ff9f7a;border:1px solid #7a3a2a;border-radius:4px;padding:2px 8px;}"
                 "#liveLabel{color:#8fb6ff;}"
                 "#errorBanner{background:#3a1f1f;border-bottom:1px solid #a3423c;}"
                 "#errorLabel{color:#ffd7d2;}"
                 "QDockWidget{color:#aab4c5;font-weight:600;}"
                 "QDockWidget::title{background:#1c212b;padding:6px 10px;text-align:left;}"
                 "#sidePanel{background:#161a22;}"
                 "#panelHeader{background:#1c212b;padding:8px 12px;color:#aab4c5;font-weight:600;}"
                 "#mutedNote{color:#8b94a6;}"
                 "#valueLabel{color:#e8edf5;font-family:Consolas,'Cascadia Mono';font-weight:600;}"
                 "#reasonLabel{background:#1b2029;border:1px solid #262c38;border-radius:4px;padding:6px;color:#c8d1e0;}"
                 "#stateLabel{color:#8fb6ff;}"
                 "QPushButton{background:#232a36;border:1px solid #323b4a;border-radius:4px;padding:4px 9px;color:#d7dce5;}"
                 "QPushButton:hover{background:#2b3442;}"
                 "QPushButton:focus{border:1px solid #4f8cff;}"
                 "QPushButton:disabled{color:#5c6678;}"
                 "#ghostButton{padding:3px 7px;}"
                 "QLineEdit,QComboBox{background:#12151b;border:1px solid #2c3442;border-radius:3px;color:#d7dce5;padding:2px 5px;selection-background-color:#2b4a7a;}"
                 "QLineEdit:focus,QComboBox:focus{border:1px solid #4f8cff;}"
                 "#inputField{padding:1px 4px;}"
                 "QComboBox QAbstractItemView{background:#161a22;color:#d7dce5;selection-background-color:#26324a;border:1px solid #323b4a;}"
                 "QCheckBox{color:#c8d1e0;spacing:5px;}"
                 "#primaryButton{background:#2b4a7a;border-color:#3b62a0;font-weight:600;padding:7px 10px;color:#ffffff;}"
                 "#primaryButton:hover{background:#345a94;}"
                 "#avatarButton{background:#1f2d44;border:1px solid #4f8cff;border-radius:15px;color:#8fb6ff;font:600 12px Consolas;padding:0;}"
                 "QTableWidget{background:#12151b;alternate-background-color:#161a22;gridline-color:#222731;border:0;}"
                 "QHeaderView::section{background:#1c212b;color:#aab4c5;border:0;border-right:1px solid #222731;padding:4px 6px;}"
                 "QTableWidget::item:selected{background:#26324a;}"
                 "QTabBar::tab{background:#1c212b;color:#aab4c5;padding:5px 15px;border:0;}"
                 "QTabBar::tab:selected{background:#12151b;color:#e8edf5;border-top:2px solid #4f8cff;}"
                 "QTabWidget::pane{border:0;border-top:1px solid #222731;}"
                 "#watchTabs QTabBar::tab{padding:5px 12px;}"
                 "QPlainTextEdit{background:#12151b;color:#c8d1e0;border:1px solid #222731;border-radius:3px;}"
                 "QScrollArea{background:transparent;border:0;}"
                 "QStatusBar{background:#161a22;border-top:1px solid #222731;color:#8b94a6;}"
                 "QStatusBar::item{border:0;}"
                 "QSplitter::handle{background:#222731;height:3px;width:3px;}"
                 "QToolTip{background:#1c212b;color:#e8edf5;border:1px solid #323b4a;}")
            : QStringLiteral(
                 "QMainWindow,QWidget{background:#f4f6fa;color:#1f2430;font-family:'Microsoft YaHei UI','Segoe UI';font-size:12px;}"
                 "QToolBar#topToolbar{background:#ffffff;border:0;border-bottom:1px solid #d8dee9;padding:0;spacing:0;}"
                 "#topBar{background:#ffffff;}"
                 "#chartBar{background:#ffffff;border-bottom:1px solid #d8dee9;}"
                 "#appTitle{font-size:15px;font-weight:600;color:#12151b;}"
                 "#virtualTag{background:#fff0e8;color:#b5471f;border:1px solid #f0c0a8;border-radius:4px;padding:2px 8px;}"
                 "#liveLabel{color:#1f5fbf;}"
                 "#errorBanner{background:#fdecec;border-bottom:1px solid #e0a3a0;}"
                 "#errorLabel{color:#8f1f1f;}"
                 "QDockWidget{color:#3b4455;font-weight:600;}"
                 "QDockWidget::title{background:#e9edf4;padding:6px 10px;text-align:left;}"
                 "#sidePanel{background:#ffffff;}"
                 "#panelHeader{background:#e9edf4;padding:8px 12px;color:#3b4455;font-weight:600;}"
                 "#mutedNote{color:#657085;}"
                 "#valueLabel{color:#12151b;font-family:Consolas,'Cascadia Mono';font-weight:600;}"
                 "#reasonLabel{background:#f7f9fc;border:1px solid #d8dee9;border-radius:4px;padding:6px;color:#2a3242;}"
                 "#stateLabel{color:#1f5fbf;}"
                 "QPushButton{background:#eef1f6;border:1px solid #cbd3e0;border-radius:4px;padding:4px 9px;color:#1f2430;}"
                 "QPushButton:hover{background:#e2e8f1;}"
                 "QPushButton:focus{border:1px solid #2b5fbf;}"
                 "QPushButton:disabled{color:#98a2b3;}"
                 "QLineEdit,QComboBox{background:#ffffff;border:1px solid #cbd3e0;border-radius:3px;color:#1f2430;padding:2px 5px;selection-background-color:#cfe0fb;}"
                 "QLineEdit:focus,QComboBox:focus{border:1px solid #2b5fbf;}"
                 "QComboBox QAbstractItemView{background:#ffffff;color:#1f2430;selection-background-color:#dbe6fb;border:1px solid #cbd3e0;}"
                 "QCheckBox{color:#2a3242;spacing:5px;}"
                 "#primaryButton{background:#2b5fbf;border-color:#2b5fbf;color:#ffffff;font-weight:600;padding:7px 10px;}"
                 "#primaryButton:hover{background:#2452a6;}"
                 "#avatarButton{background:#dbe6fb;border:1px solid #2b5fbf;border-radius:15px;color:#1f5fbf;font:600 12px Consolas;padding:0;}"
                 "QTableWidget{background:#ffffff;alternate-background-color:#f7f9fc;gridline-color:#e2e7ef;border:0;}"
                 "QHeaderView::section{background:#e9edf4;color:#3b4455;border:0;border-right:1px solid #d8dee9;padding:4px 6px;}"
                 "QTableWidget::item:selected{background:#dbe6fb;}"
                 "QTabBar::tab{background:#e9edf4;color:#3b4455;padding:5px 15px;border:0;}"
                 "QTabBar::tab:selected{background:#ffffff;color:#12151b;border-top:2px solid #2b5fbf;}"
                 "QTabWidget::pane{border:0;border-top:1px solid #d8dee9;}"
                 "#watchTabs QTabBar::tab{padding:5px 12px;}"
                 "QPlainTextEdit{background:#ffffff;color:#2a3242;border:1px solid #d8dee9;border-radius:3px;}"
                 "QScrollArea{background:transparent;border:0;}"
                 "QStatusBar{background:#ffffff;border-top:1px solid #d8dee9;color:#657085;}"
                 "QStatusBar::item{border:0;}"
                 "QSplitter::handle{background:#d8dee9;height:3px;width:3px;}"
                 "QToolTip{background:#ffffff;color:#1f2430;border:1px solid #cbd3e0;}");
  setStyleSheet(qss);
  if (chart_) chart_->set_theme(dark_, up_color_, down_color_);
  if (equity_curve_) {
    equity_curve_->set_colors(QColor(0x4f, 0x8c, 0xff), dark ? QColor(0x1b, 0x20, 0x29) : QColor(0xf7, 0xf9, 0xfc),
                              dark ? QColor(0x26, 0x2c, 0x38) : QColor(0xd8, 0xde, 0xe9),
                              dark ? QColor(0x8b, 0x94, 0xa6) : QColor(0x65, 0x70, 0x85));
  }
  if (theme_button_) theme_button_->setToolTip(dark_ ? "切换浅色主题（Ctrl+T）" : "切换深色主题（Ctrl+T）");
  refresh_icons();
  recolor_watch();
  refresh_account_snapshot();
  if (personal_center_) {
    personal_center_->apply_theme(dark_, up_color_, down_color_);
  }
}

void MainWindow::refresh_icons() {
  const QColor color = dark_ ? QColor(0xd7, 0xdc, 0xe5) : QColor(0x1f, 0x24, 0x30);
  for (auto& [button, name] : icon_buttons_) {
    if (!button) continue;
    if (button == running_button_) continue;
    button->setIcon(make_line_icon(name, color));
  }
  if (running_button_) {
    running_button_->setIcon(make_line_icon(running_ ? "stop" : "play", QColor(0xff, 0xff, 0xff)));
  }
  if (theme_button_) theme_button_->setIcon(make_line_icon(dark_ ? "sun" : "moon", color));
}

void MainWindow::apply_palette() {}

// ---------------------------------------------------------------------------
// 命令面板、快捷键与预置布局

void MainWindow::build_palette() {
  palette_ = new CommandPalette(this);
  connect(palette_, &CommandPalette::chosen, this, &MainWindow::on_command_chosen);
}

void MainWindow::register_commands() {
  commands_.clear();
  auto add = [this](const QString& id, const QString& title, const QString& hint,
                    const QString& shortcut, std::function<void()> fn) {
    commands_.push_back(Command{id, title, hint, shortcut, std::move(fn)});
    if (!shortcut.isEmpty()) {
      auto* sc = new QShortcut(QKeySequence(shortcut), this);
      sc->setContext(Qt::WindowShortcut);
      connect(sc, &QShortcut::activated, this, [this, id] { run_command(id); });
    }
  };
  add("palette", "打开命令面板", "搜索命令、合约与最近决策", "Ctrl+K", [this] { open_palette(); });
  add("toggle_run", "开始 / 停止决策", "停止只停新决策，持仓继续盯市", "Ctrl+Space",
      [this] { on_toggle_running(); });
  add("theme", "切换深 / 浅主题", "集中色彩令牌", "Ctrl+T", [this] {
    set_theme_mode(dark_ ? "light" : "dark");
  });
  add("profile", "打开个人中心", "本地档案 / 偏好设置 / 交易与模型 / 数据与存储", "Ctrl+I",
      [this] { open_personal_center("overview"); });
  add("settings", "图表与配色设置", "指标开关 / 涨跌色 / 价格闪烁", "", [this] { open_chart_settings(); });
  add("screenshot", "保存图表截图", "写入 data/screenshots", "Ctrl+Shift+S", [this] {
    QDir dir(data_root_);
    dir.mkpath("screenshots");
    const QString path =
        dir.filePath("screenshots/chart_" + QDateTime::currentDateTime().toString("yyyyMMdd_HHmmss") + ".png");
    const bool ok = chart_->grab().save(path);
    append_log(ok ? "图表截图已保存: " + path : "图表截图保存失败: " + path);
    if (!ok) toast("图表截图保存失败：" + path);
  });
  add("record", "开 / 关实时录制", "按批次写入 Parquet 数据湖", "Ctrl+R", [this] {
    recording_ = !recording_;
    status_record_label_->setText(recording_ ? "录制 开" : "录制 关");
    emit recordingChanged(recording_);
  });
  add("add_symbol", "添加自选合约", "从合约列表可视化选择", "Ctrl+N",
      [this] { open_symbol_picker(); });
  add("retry", "重试行情拉取", "立即重试当前行情源", "F5", [this] {
    QMetaObject::invokeMethod(worker_, "retryNow", Qt::QueuedConnection);
  });
  add("preset_day", "预置布局：日内", "五区完整显示，聚焦决策日志", "Alt+1",
      [this] { apply_preset(QStringLiteral("日内")); });
  add("preset_research", "预置布局：研究", "放大底部实验对比面板", "Alt+2",
      [this] { apply_preset(QStringLiteral("研究")); });
  add("preset_replay", "预置布局：回放", "收起自选，聚焦日志与档案", "Alt+3",
      [this] { apply_preset(QStringLiteral("回放")); });
  add("show_watch", "显示 / 隐藏自选面板", "", "", [this] { watch_dock_->setVisible(!watch_dock_->isVisible()); });
  add("show_account", "显示 / 隐藏账户面板", "", "", [this] { account_dock_->setVisible(!account_dock_->isVisible()); });
  add("show_bottom", "显示 / 隐藏底部面板", "", "", [this] { bottom_dock_->setVisible(!bottom_dock_->isVisible()); });
  add("log", "查看运行日志", "", "", [this] {
    bottom_dock_->show();
    bottom_tabs_->setCurrentWidget(log_panel_);
  });
  add("experiments", "查看实验对比与样本外结论", "", "", [this] {
    bottom_dock_->show();
    bottom_tabs_->setCurrentWidget(experiment_panel_);
    if (experiment_tab_dirty_) reload_experiments();
  });
}

QVector<PaletteItem> MainWindow::palette_items() const {
  QVector<PaletteItem> items;
  for (const auto& cmd : commands_) {
    PaletteItem item;
    item.id = "cmd:" + cmd.id;
    item.title = cmd.title;
    item.hint = cmd.shortcut.isEmpty() ? cmd.hint : cmd.hint + "  [" + cmd.shortcut + "]";
    items.push_back(item);
  }
  for (const QString& sym : all_symbols()) {
    PaletteItem item;
    item.id = "sym:" + sym;
    item.title = sym + "  " + instrument_names_.value(sym, "");
    item.hint = "切换图表标的";
    items.push_back(item);
  }
  if (decision_table_ != nullptr) {
    for (int r = 0; r < decision_table_->rowCount() && r < 60; ++r) {
      auto* id_item = decision_table_->item(r, 0);
      if (!id_item) continue;
      PaletteItem item;
      item.id = "dec:" + id_item->text();
      item.title = id_item->text();
      auto* sym_item = decision_table_->item(r, 2);
      auto* act_item = decision_table_->item(r, 3);
      item.hint = "最近决策 · " + (sym_item ? sym_item->text() : QString()) + " " +
                  (act_item ? act_item->text() : QString());
      items.push_back(item);
    }
  }
  return items;
}

void MainWindow::open_palette() {
  palette_->set_items(palette_items());
  palette_->adjustSize();
  const QPoint center = mapToGlobal(rect().center());
  palette_->move(center.x() - palette_->width() / 2, center.y() - 180);
  palette_->focus_input();
  palette_->show();
  palette_->raise();
  palette_->activateWindow();
}

void MainWindow::on_command_chosen(const QString& id) {
  if (id.startsWith("cmd:")) {
    run_command(id.mid(4));
  } else if (id.startsWith("sym:")) {
    select_symbol(id.mid(4));
  } else if (id.startsWith("dec:")) {
    emit detailRequested(id.mid(4));
  }
}

void MainWindow::run_command(const QString& id) {
  for (const auto& cmd : commands_) {
    if (cmd.id == id) {
      if (cmd.run) cmd.run();
      return;
    }
  }
}

void MainWindow::set_preset_combo(const QString& name) {
  if (!preset_combo_) return;
  preset_combo_->blockSignals(true);
  const int idx = preset_combo_->findText(name);
  if (idx >= 0) preset_combo_->setCurrentIndex(idx);
  preset_combo_->blockSignals(false);
}

void MainWindow::apply_preset(const QString& name) {
  if (!watch_dock_ || !account_dock_ || !bottom_dock_) return;
  set_preset_combo(name);
  if (name == "研究") {
    watch_dock_->show();
    account_dock_->show();
    bottom_dock_->show();
    resizeDocks({watch_dock_, account_dock_}, {205, 350}, Qt::Horizontal);
    resizeDocks({bottom_dock_}, {360}, Qt::Vertical);
    bottom_tabs_->setCurrentWidget(experiment_panel_);
    if (experiment_tab_dirty_) reload_experiments();
  } else if (name == "回放") {
    watch_dock_->hide();
    account_dock_->show();
    bottom_dock_->show();
    resizeDocks({account_dock_}, {330}, Qt::Horizontal);
    resizeDocks({bottom_dock_}, {220}, Qt::Vertical);
    bottom_tabs_->setCurrentWidget(log_panel_);
  } else {
    watch_dock_->show();
    account_dock_->show();
    bottom_dock_->show();
    resizeDocks({watch_dock_, account_dock_}, {250, 350}, Qt::Horizontal);
    resizeDocks({bottom_dock_}, {220}, Qt::Vertical);
    bottom_tabs_->setCurrentWidget(decision_panel_);
  }
}

void MainWindow::cycle_preset() {
  if (!preset_combo_) return;
  preset_combo_->setCurrentIndex((preset_combo_->currentIndex() + 1) % preset_combo_->count());
}

// ---------------------------------------------------------------------------
// 图表与配色设置

void MainWindow::open_chart_settings() {
  QDialog dlg(this);
  dlg.setWindowTitle("图表与配色设置");
  auto* lay = new QVBoxLayout(&dlg);
  auto* form = new QFormLayout();
  auto* scheme = new QComboBox(&dlg);
  scheme->addItem("红涨绿跌（默认）", "red_up");
  scheme->addItem("绿涨红跌", "green_up");
  scheme->setCurrentIndex(up_color_.red() > up_color_.green() ? 0 : 1);
  form->addRow("涨跌配色", scheme);
  auto* ma = new QCheckBox("显示均线 MA5 / MA20", &dlg);
  ma->setChecked(chart_->show_ma());
  auto* vol = new QCheckBox("显示成交量", &dlg);
  vol->setChecked(chart_->show_volume());
  auto* grid = new QCheckBox("显示网格", &dlg);
  grid->setChecked(chart_->show_grid());
  auto* flash = new QCheckBox("价格变动闪烁（默认关闭）", &dlg);
  flash->setChecked(flash_enabled_);
  form->addRow(ma);
  form->addRow(vol);
  form->addRow(grid);
  form->addRow(flash);
  lay->addLayout(form);
  auto* note = new QLabel("数值等宽右对齐；100%–200% DPI 由 Qt 高 DPI 渲染自动适配。", &dlg);
  note->setObjectName("mutedNote");
  lay->addWidget(note);
  auto* buttons = new QHBoxLayout();
  auto* cancel = new QPushButton("取消", &dlg);
  auto* ok = new QPushButton("应用", &dlg);
  buttons->addStretch(1);
  buttons->addWidget(cancel);
  buttons->addWidget(ok);
  lay->addLayout(buttons);
  connect(cancel, &QPushButton::clicked, &dlg, &QDialog::reject);
  connect(ok, &QPushButton::clicked, &dlg, &QDialog::accept);
  if (dlg.exec() != QDialog::Accepted) return;

  if (scheme->currentData().toString() == "red_up") {
    up_color_ = QColor(0xe5, 0x48, 0x4d);
    down_color_ = QColor(0x30, 0xa4, 0x6c);
  } else {
    up_color_ = QColor(0x30, 0xa4, 0x6c);
    down_color_ = QColor(0xe5, 0x48, 0x4d);
  }
  flash_enabled_ = flash->isChecked();
  chart_->set_show_ma(ma->isChecked());
  chart_->set_show_volume(vol->isChecked());
  chart_->set_show_grid(grid->isChecked());
  QSettings s;
  s.setValue("ui/up", up_color_.name());
  s.setValue("ui/down", down_color_.name());
  s.setValue("ui/flash", flash_enabled_);
  apply_theme(dark_);
  append_log("图表设置已应用");
  if (personal_center_) personal_center_->reload_preferences();
}

// ---------------------------------------------------------------------------
// 数据事件

void MainWindow::update_watch_row(const QuoteEvent& ev) {
  const auto it = watch_row_.find(ev.symbol);
  if (ev.prev_close_raw > 0) prev_close_[ev.symbol] = ev.prev_close_raw;
  const qint64 base = prev_close_.value(ev.symbol, 0);
  QString pct = "--";
  if (base > 0) {
    const double change = (static_cast<double>(ev.last_raw) - static_cast<double>(base)) /
                          static_cast<double>(base) * 100.0;
    pct = QString("%1%2%").arg(change >= 0 ? "+" : "").arg(change, 0, 'f', 2);
  }
  const bool changed = last_price_.contains(ev.symbol) && last_price_.value(ev.symbol) != ev.last_raw;
  last_price_.insert(ev.symbol, ev.last_raw);
  if (it == watch_row_.end()) return;
  const int row = it.value();
  auto* last_item = watch_->item(row, 2);
  auto* pct_item = watch_->item(row, 3);
  if (!last_item || !pct_item) return;
  last_item->setText(fmt_dec(ev.last_raw));
  pct_item->setText(pct);
  const QColor color = (base > 0 && ev.last_raw >= base) ? up_color_ : down_color_;
  last_item->setForeground(color);
  pct_item->setForeground(color);
  if (flash_enabled_ && changed) {
    QColor tint = color;
    tint.setAlpha(60);
    last_item->setBackground(tint);
    pct_item->setBackground(tint);
    const QString sym = ev.symbol;
    const qint64 expected = ev.last_raw;
    QTimer::singleShot(280, this, [this, sym, expected] {
      if (last_price_.value(sym) != expected) return;
      const int r = watch_row_.value(sym, -1);
      if (r < 0) return;
      if (auto* a = watch_->item(r, 2)) a->setBackground(QBrush());
      if (auto* b = watch_->item(r, 3)) b->setBackground(QBrush());
    });
  }
}

void MainWindow::on_quote(const QuoteEvent& ev) {
  update_watch_row(ev);
  status_clock_label_->setText("时钟 " + fmt_time(ev.ts));
  // 仅统计阻断性质量标记；turnover_saturated 只披露不阻断，不计入告警计数。
  if ((ev.quality & static_cast<int>(qft::market::kBlockingFlags)) != 0 && status_flag_label_) {
    status_flag_label_->setText(QString("标记 %1").arg(++flagged_count_));
  }
}

void MainWindow::on_bar(const BarEvent& ev) {
  chart_->add_bar(ev);
  ++bar_count_;
}

void MainWindow::on_history(const HistoryEvent& ev) {
  chart_->set_history(ev.symbol, ev.bars);
  if (ev.symbol == chart_->symbol() && !ev.bars.isEmpty()) {
    append_log(QString("历史 K 线已就绪 %1: %2 根（最新 %3）")
                   .arg(ev.symbol)
                   .arg(ev.bars.size())
                   .arg(fmt_time(ev.bars.last().ts)));
  }
}

void MainWindow::on_decision(const QString& id, qint64 ts, const QString& symbol,
                             const QString& action, qint64 qty, const QString& model,
                             const QString& reason) {
  prepend_row(decision_table_,
              {id, fmt_time(ts), symbol, action, QString::number(qty), model, "—", reason});
  latest_reason_label_->setText(
      QString("%1 %2 %3 x%4\n%5").arg(id, action, symbol).arg(qty).arg(reason));
  append_log(QString("决策 %1 %2 %3 x%4 %5").arg(id, action, symbol).arg(qty).arg(reason));
  if (bottom_tabs_->currentWidget() == experiment_panel_ && experiment_tab_dirty_) {
    reload_experiments();
  }
}

void MainWindow::on_fill(const QString& decisionId, qint64 ts, const QString& symbol,
                         const QString& action, qint64 qty, qint64 priceRaw, qint64 feeRaw,
                         qint64 pnlRaw) {
  prepend_row(fill_table_, {decisionId, fmt_time(ts), symbol, action, QString::number(qty),
                            fmt_dec(priceRaw), fmt_dec(feeRaw, 4), fmt_dec(pnlRaw)});
  chart_->add_marker(symbol, decisionId, ts, priceRaw, action == "BUY");
}

void MainWindow::on_sample(const QString& sampleId, const QString& decisionId, qint64 ts,
                           const QString& symbol, qint64 qty, qint64 priceRaw,
                           const QString& reason, qint64 pnlRaw) {
  prepend_row(sample_table_, {sampleId, decisionId, fmt_time(ts), symbol, QString::number(qty),
                              fmt_dec(priceRaw), fmt_dec(pnlRaw), assumption_summary(), reason});
  for (int r = 0; r < decision_table_->rowCount(); ++r) {
    auto* id_item = decision_table_->item(r, 0);
    if (!id_item || id_item->text() != decisionId) continue;
    if (auto* sample_item = decision_table_->item(r, 6)) {
      sample_item->setText(sampleId + " / " + fmt_dec(pnlRaw));
    }
    break;
  }
  // 图表标记由虚拟成交事件添加（on_fill），样本事件不重复打点，保证标记不丢不重。
  append_log(QString("抛出样本 %1（来源 %2）%3 x%4 已实现=%5；训练样本已沉淀")
                 .arg(sampleId, decisionId, symbol)
                 .arg(qty)
                 .arg(fmt_dec(pnlRaw)));
}

void MainWindow::on_account(qint64 cashRaw, qint64 realizedRaw, qint64 unrealizedRaw,
                            qint64 equityRaw, int sampleCount) {
  has_account_snapshot_ = true;
  last_cash_raw_ = cashRaw;
  last_realized_raw_ = realizedRaw;
  last_unrealized_raw_ = unrealizedRaw;
  last_equity_raw_ = equityRaw;
  last_sample_count_ = sampleCount;
  if (equity_curve_) equity_curve_->add_point(equityRaw);
  refresh_account_snapshot();
}

void MainWindow::refresh_account_snapshot() {
  if (!has_account_snapshot_ || cash_label_ == nullptr) return;
  cash_label_->setText(fmt_dec(last_cash_raw_));
  realized_label_->setText(fmt_dec(last_realized_raw_));
  unrealized_label_->setText(fmt_dec(last_unrealized_raw_));
  equity_label_->setText(fmt_dec(last_equity_raw_));
  if (samples_label_) samples_label_->setText(QString::number(last_sample_count_));
  const auto color_for = [this](qint64 raw) {
    if (raw == 0) return dark_ ? QColor(0xd7, 0xdc, 0xe5) : QColor(0x1f, 0x24, 0x30);
    return raw > 0 ? up_color_ : down_color_;
  };
  const QColor rc = color_for(last_realized_raw_);
  const QColor uc = color_for(last_unrealized_raw_);
  realized_label_->setStyleSheet(QString("color:%1;").arg(rc.name()));
  unrealized_label_->setStyleSheet(QString("color:%1;").arg(uc.name()));
  if (account_summary_label_) {
    account_summary_label_->setText(
        QString("现金 %1 · 权益 %2\n已实现 %3 · 未实现 %4")
            .arg(fmt_dec(last_cash_raw_), fmt_dec(last_equity_raw_), fmt_dec(last_realized_raw_),
                 fmt_dec(last_unrealized_raw_)));
  }
}

void MainWindow::on_positions(const QStringList& rows) {
  position_table_->setRowCount(0);
  for (const auto& line : rows) {
    const auto cols = line.split('|');
    if (cols.size() != 5) continue;
    const int r = position_table_->rowCount();
    position_table_->insertRow(r);
    set_row(position_table_, r, cols);
  }
}

void MainWindow::on_status(const QString& message, bool liveOk) {
  live_label_->setText(message);
  live_label_->setStyleSheet(liveOk ? "color:#8fb6ff;" : "color:#f5a524;");
  if (!liveOk && live_ok_) toast("行情/状态异常：" + message);
  live_ok_ = liveOk;
  if (personal_center_) personal_center_->set_live_status(message, liveOk);
  if (error_banner_ && error_label_) {
    error_label_->setText(message);
    error_banner_->setVisible(!liveOk);
  }
}

void MainWindow::on_log(const QString& message) {
  append_log(message);
  if (message.contains("失败") || message.contains("非法") || message.contains("无效") ||
      message.contains("缺失")) {
    if (!message.contains("拉取失败")) toast(message);
  }
}

void MainWindow::append_log(const QString& text) {
  prepend_row(log_table_, {QDateTime::currentDateTime().toString("HH:mm:ss"), text}, 1500);
}

void MainWindow::on_decision_detail(const QString& decisionId, const QString& text) {
  QDialog dialog(this);
  dialog.setWindowTitle("决策详情 · " + decisionId);
  dialog.resize(780, 500);
  auto* layout = new QVBoxLayout(&dialog);
  auto* view = new QPlainTextEdit(&dialog);
  view->setReadOnly(true);
  view->setPlainText(text);
  layout->addWidget(view);
  auto* buttons = new QHBoxLayout();
  auto* copy = new QPushButton("复制", &dialog);
  copy->setObjectName("ghostButton");
  copy->setIcon(make_line_icon("copy", dark_ ? QColor(0xd7, 0xdc, 0xe5) : QColor(0x1f, 0x24, 0x30)));
  connect(copy, &QPushButton::clicked, &dialog, [text] {
    QApplication::clipboard()->setText(text);
  });
  auto* close = new QPushButton("关闭", &dialog);
  connect(close, &QPushButton::clicked, &dialog, &QDialog::accept);
  buttons->addStretch(1);
  buttons->addWidget(copy);
  buttons->addWidget(close);
  layout->addLayout(buttons);
  dialog.exec();
}

void MainWindow::on_marker_clicked(const QString& decisionId) {
  bottom_dock_->show();
  bottom_tabs_->setCurrentWidget(decision_panel_);
  for (int r = 0; r < decision_table_->rowCount(); ++r) {
    auto* item = decision_table_->item(r, 0);
    if (item && item->text() == decisionId) {
      decision_table_->setCurrentCell(r, 0);
      break;
    }
  }
  emit detailRequested(decisionId);
}

void MainWindow::on_stats(int qualityFlags, int gaps, bool recording, int pending,
                          qint64 latencyMs) {
  (void)latencyMs;
  recording_ = recording;
  if (flagged_count_ < qualityFlags) flagged_count_ = qualityFlags;
  gap_count_ = gaps;
  status_flag_label_->setText(QString("标记 %1").arg(flagged_count_));
  status_gap_label_->setText(QString("缺口 %1").arg(gap_count_));
  status_queue_label_->setText(QString("队列 %1").arg(pending));
  status_record_label_->setText(recording ? "录制 开" : "录制 关");
  status_record_label_->setStyleSheet(recording ? "color:#f5a524;font-weight:600;" : "");
  status_flag_label_->setStyleSheet(qualityFlags > 0 ? "color:#f5a524;" : "");
  status_gap_label_->setStyleSheet(gaps > 0 ? "color:#f5a524;" : "");
}

QString MainWindow::fmt_time(qint64 ts_ns) const { return ::fmt_time(ts_ns); }
QString MainWindow::fmt_dec(qint64 raw, int decimals) const {
  const QString text = ::fmt_dec(raw, decimals);
  return thousands_ ? insert_thousands(text) : text;
}

void MainWindow::on_experiment_archived(const QString& experimentId, const QString& dir) {
  (void)experimentId;
  (void)dir;
  experiment_tab_dirty_ = true;
  if (bottom_tabs_ && bottom_tabs_->currentWidget() == experiment_panel_) reload_experiments();
  if (personal_center_ && pc_active_) personal_center_->refresh_all();
}

// ---------------------------------------------------------------------------
// 实验对比与评估

void MainWindow::reload_experiments() {
  if (experiment_table_ == nullptr) return;
  experiments_.clear();
  experiment_tab_dirty_ = false;
  const QString prevSelected = selected_experiment_;
  const QDir root(QDir(data_root_).filePath("experiments"));
  const QStringList dirs = root.entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
  for (const QString& dirName : dirs) {
    const QDir expDir(root.filePath(dirName));
    const QJsonObject exp = read_json_object(expDir.filePath("experiment.json"));
    if (exp.isEmpty()) continue;
    const QJsonObject metrics = read_json_object(expDir.filePath("metrics.json"));
    const QJsonObject assumptions = exp.value("assumptions").toObject();
    QJsonObject study;
    bool hasStudy = false;
    QJsonObject inlineStudy = read_json_object(expDir.filePath("study.json"));
    if (!inlineStudy.isEmpty()) {
      study = inlineStudy;
      hasStudy = true;
    } else {
      for (const QString& studiesName : {QStringLiteral("studies"), QStringLiteral("study")}) {
        const QDir studiesDir(QDir(data_root_).filePath(studiesName));
        const QStringList files = studiesDir.entryList({"*.json"}, QDir::Files, QDir::Name);
        for (const QString& f : files) {
          const QJsonObject candidate = read_json_object(studiesDir.filePath(f));
          if (candidate.value("input").toObject().value("experiment_id").toString() ==
              exp.value("experiment_id").toString()) {
            study = candidate;
            hasStudy = true;
            break;
          }
        }
        if (hasStudy) break;
      }
    }
    ExpEntry e;
    e.id = exp.value("experiment_id").toString(dirName);
    e.comparabilityKey = exp.value("comparability_key").toString();
    e.comparability = e.comparabilityKey;
    e.model = exp.value("model").toString();
    e.version = exp.value("model_version").toString();
    QStringList paramParts;
    const QJsonObject params = exp.value("params").toObject();
    for (auto it = params.constBegin(); it != params.constEnd(); ++it) {
      paramParts << it.key() + "=" + it.value().toString();
    }
    e.params = paramParts.join(" ");
    e.cash = exp.value("initial_cash").toString();
    e.assumptions =
        QString("滑%1bp/费%2bp/最小%3/量%4bp/%5")
            .arg(assumptions.value("slippage_bps").toInt())
            .arg(assumptions.value("fee_bps").toInt())
            .arg(assumptions.value("min_fee").toString())
            .arg(assumptions.value("max_volume_ratio_bps").toInt())
            .arg(assumptions.value("pricing").toString("next_quote"));
    e.fills = metrics.value("trades").toInt();
    e.samples = metrics.value("samples").toInt();
    e.realized = metrics.value("realized_pnl").toString();
    if (hasStudy) {
      const QJsonObject h = study.value("holdout").toObject();
      e.verdict = QString("%1 · p_adj=%2 · trials=%3")
                      .arg(h.value("verdict").toString("未评估"))
                      .arg(h.value("p_value_adjusted").toDouble(), 0, 'f', 4)
                      .arg(h.value("trials").toInt());
    } else {
      e.verdict = "未评估（运行 research/run_study.py）";
    }
    QString detail;
    detail += QString("实验 %1\n可比键 %2（与所选基准不同即不可直接比较）\n").arg(e.id, e.comparabilityKey);
    detail += QString("模型 %1 · 版本 %2\n参数 %3\n初始资金 %4\n成交假设 %5\n")
                  .arg(e.model, e.version, e.params, e.cash, e.assumptions);
    detail += QString("统计 交易 %1 · 抛出样本 %2 · 拒绝 %3 · Bar %4 · 处理行情 %5\n")
                  .arg(e.fills)
                  .arg(e.samples)
                  .arg(metrics.value("rejections").toInt())
                  .arg(metrics.value("bars").toInt())
                  .arg(metrics.value("quotes_processed").toInt());
    detail += QString("结果 最终现金 %1 · 最终权益 %2 · 已实现 %3 · 总费用 %4\n")
                  .arg(metrics.value("final_cash").toString(), metrics.value("final_equity").toString(),
                       metrics.value("realized_pnl").toString(), metrics.value("total_fee").toString());
    detail += QString("数据指纹 %1\n运行指纹 %2\n").arg(exp.value("data_fingerprint").toString(),
                                                       exp.value("run_fingerprint").toString());
    if (hasStudy) {
      detail += "\n样本外结论（留出段；不隐藏训练段收益，训练/验证试验见 study.json）:\n";
      detail += QString::fromUtf8(
          QJsonDocument(study.value("holdout").toObject()).toJson(QJsonDocument::Indented));
      detail += "\n留出段守卫: " +
                QString::fromUtf8(
                    QJsonDocument(study.value("holdout_lock").toObject()).toJson(QJsonDocument::Compact));
    } else {
      detail += "\n未运行研究层：无样本外评估，不显示“最优参数”或收益排名。\n";
    }
    e.detail = detail;
    experiments_.push_back(e);
  }

  experiment_table_->blockSignals(true);
  experiment_table_->setRowCount(0);
  for (int i = 0; i < experiments_.size(); ++i) {
    const auto& e = experiments_[i];
    experiment_table_->insertRow(i);
    set_row(experiment_table_, i,
            {e.id, e.comparabilityKey, e.model + " " + e.version.left(18), e.params, e.cash,
             e.assumptions, QString("%1 / %2").arg(e.fills).arg(e.samples), e.realized, e.verdict,
             ""});
  }
  experiment_table_->blockSignals(false);

  selected_experiment_.clear();
  if (!experiments_.isEmpty()) {
    int row = 0;
    if (!prevSelected.isEmpty()) {
      for (int i = 0; i < experiments_.size(); ++i) {
        if (experiments_[i].id == prevSelected) {
          row = i;
          break;
        }
      }
    }
    selected_experiment_ = experiments_[row].id;
    experiment_table_->blockSignals(true);
    experiment_table_->setCurrentCell(row, 0);
    experiment_table_->blockSignals(false);
  }
  update_experiment_comparability();
  update_experiment_detail();
}

void MainWindow::update_experiment_comparability() {
  if (experiment_table_ == nullptr) return;
  QString baseline;
  for (const auto& e : experiments_) {
    if (e.id == selected_experiment_) {
      baseline = e.comparabilityKey;
      break;
    }
  }
  for (int r = 0; r < experiments_.size() && r < experiment_table_->rowCount(); ++r) {
    auto* item = experiment_table_->item(r, 9);
    if (!item) continue;
    if (baseline.isEmpty()) {
      item->setText("—");
      continue;
    }
    if (experiments_[r].comparabilityKey == baseline) {
      item->setText(experiments_[r].id == selected_experiment_ ? "基准 / 可比" : "可比");
    } else {
      item->setText("不可直接比较");
    }
  }
}

void MainWindow::update_experiment_detail() {
  if (experiment_detail_ == nullptr) return;
  const int row = experiment_table_ ? experiment_table_->currentRow() : -1;
  if (row < 0 || row >= experiments_.size()) {
    selected_experiment_.clear();
    experiment_detail_->setPlainText(QString());
    update_experiment_comparability();
    return;
  }
  selected_experiment_ = experiments_[row].id;
  experiment_detail_->setPlainText(experiments_[row].detail);
  update_experiment_comparability();
}

// ---------------------------------------------------------------------------
// 主题模式、设置回填与个人中心

bool MainWindow::system_prefers_dark() const {
  const Qt::ColorScheme scheme = QGuiApplication::styleHints()->colorScheme();
  if (scheme == Qt::ColorScheme::Dark) return true;
  if (scheme == Qt::ColorScheme::Light) return false;
  return QGuiApplication::palette().color(QPalette::Window).lightness() < 128;
}

void MainWindow::set_theme_mode(const QString& mode) {
  if (mode != "dark" && mode != "light" && mode != "system") return;
  theme_mode_ = mode;
  dark_ = mode == "system" ? system_prefers_dark() : mode == "dark";
  QSettings s;
  s.setValue("ui/themeMode", theme_mode_);
  s.setValue("ui/dark", dark_);
  apply_theme(dark_);
  if (personal_center_) personal_center_->reload_preferences();
}

void MainWindow::apply_settings_to_controls(const SettingsRequest& req) {
  settings_ = req;
  if (model_combo_) {
    const QSignalBlocker block(model_combo_);
    const int idx = model_combo_->findText(req.model);
    if (idx >= 0) model_combo_->setCurrentIndex(idx);
  }
  if (timeframe_combo_) {
    const int idx = timeframe_combo_->findData(req.timeframe);
    if (idx >= 0) timeframe_combo_->setCurrentIndex(idx);
  }
  if (pricing_combo_) {
    const int idx = pricing_combo_->findData(req.pricing);
    if (idx >= 0) pricing_combo_->setCurrentIndex(idx);
  }
  if (cash_edit_) cash_edit_->setText(req.cash);
  if (min_fee_edit_) min_fee_edit_->setText(req.min_fee);
  if (slippage_edit_) slippage_edit_->setText(QString::number(req.slippage_bps));
  if (fee_edit_) fee_edit_->setText(QString::number(req.fee_bps));
  if (volume_cap_edit_) volume_cap_edit_->setText(QString::number(req.max_volume_ratio_bps));
  rebuild_param_form(settings_.model);
}

PersonalCenterPage* MainWindow::ensure_personal_center() {
  if (personal_center_ != nullptr) return personal_center_;
  personal_center_ = new PersonalCenterPage(data_root_, this);
  personal_center_->hide();
  personal_center_->setGeometry(rect());

  connect(personal_center_, &PersonalCenterPage::backRequested, this,
          [this] { close_personal_center(); });
  connect(personal_center_, &PersonalCenterPage::openExperimentsRequested, this, [this] {
    close_personal_center();
    apply_preset(QStringLiteral("研究"));
    if (bottom_dock_) bottom_dock_->show();
    if (bottom_tabs_) bottom_tabs_->setCurrentWidget(experiment_panel_);
    if (experiment_tab_dirty_) reload_experiments();
  });
  connect(personal_center_, &PersonalCenterPage::themeModeChanged, this,
          [this](const QString& mode) { set_theme_mode(mode); });
  connect(personal_center_, &PersonalCenterPage::colorSchemeChanged, this, [this](bool red_up) {
    if (red_up) {
      up_color_ = QColor(0xe5, 0x48, 0x4d);
      down_color_ = QColor(0x30, 0xa4, 0x6c);
    } else {
      up_color_ = QColor(0x30, 0xa4, 0x6c);
      down_color_ = QColor(0xe5, 0x48, 0x4d);
    }
    QSettings s;
    s.setValue("ui/up", up_color_.name());
    s.setValue("ui/down", down_color_.name());
    apply_theme(dark_);
    append_log(red_up ? "涨跌配色已切换：红涨绿跌" : "涨跌配色已切换：绿涨红跌");
    if (personal_center_) personal_center_->reload_preferences();
  });
  connect(personal_center_, &PersonalCenterPage::flashChanged, this, [this](bool on) {
    flash_enabled_ = on;
    QSettings().setValue("ui/flash", on);
    append_log(on ? "价格变动闪烁已开启" : "价格变动闪烁已关闭");
  });
  connect(personal_center_, &PersonalCenterPage::thousandsChanged, this, [this](bool on) {
    thousands_ = on;
    QSettings().setValue("ui/thousands", on);
    refresh_account_snapshot();
  });
  connect(personal_center_, &PersonalCenterPage::gapMarkerChanged, this, [this](bool on) {
    gap_marker_ = on;
    QSettings().setValue("ui/gapMarker", on);
    if (chart_) chart_->set_show_gap(on);
  });
  connect(personal_center_, &PersonalCenterPage::defaultsSaved, this,
          [this](const SettingsRequest& req) {
            apply_settings_to_controls(req);
            save_session_settings();
            append_log("个人中心：已保存默认实验配置（仅对之后启动的实验生效）");
          });
  connect(personal_center_, &PersonalCenterPage::experimentsChanged, this, [this] {
    experiment_tab_dirty_ = true;
    reload_experiments();
  });
  connect(personal_center_, &PersonalCenterPage::logMessage, this,
          [this](const QString& text) { append_log(text); });

  personal_center_->apply_theme(dark_, up_color_, down_color_);
  personal_center_->set_defaults(settings_);
  personal_center_->set_live_status(live_label_ ? live_label_->text() : QStringLiteral("真实行情 · 实时接入"),
                                    live_ok_);
  return personal_center_;
}

void MainWindow::open_personal_center(const QString& tab) {
  PersonalCenterPage* page = ensure_personal_center();
  if (page == nullptr) return;
  if (!pc_active_) {
    pc_prev_toolbar_ = top_toolbar_ && top_toolbar_->isVisible();
    pc_prev_watch_ = watch_dock_ && watch_dock_->isVisible();
    pc_prev_account_ = account_dock_ && account_dock_->isVisible();
    pc_prev_bottom_ = bottom_dock_ && bottom_dock_->isVisible();
    pc_prev_status_ = statusBar() && statusBar()->isVisible();
    pc_prev_central_ = centralWidget() && centralWidget()->isVisible();
    if (top_toolbar_) top_toolbar_->hide();
    if (watch_dock_) watch_dock_->hide();
    if (account_dock_) account_dock_->hide();
    if (bottom_dock_) bottom_dock_->hide();
    if (statusBar()) statusBar()->hide();
    if (centralWidget()) centralWidget()->hide();
    pc_active_ = true;
  }
  page->setGeometry(rect());
  page->set_defaults(settings_);
  page->reload_preferences();
  page->refresh_all();
  page->apply_theme(dark_, up_color_, down_color_);
  page->set_live_status(live_label_ ? live_label_->text() : QStringLiteral("真实行情 · 实时接入"),
                        live_ok_);
  page->show_tab(tab);
  page->show();
  page->raise();
  page->setFocus();
}

void MainWindow::close_personal_center() {
  if (personal_center_) personal_center_->hide();
  if (!pc_active_) return;
  pc_active_ = false;
  if (centralWidget() && pc_prev_central_) centralWidget()->show();
  if (top_toolbar_ && pc_prev_toolbar_) top_toolbar_->show();
  if (watch_dock_ && pc_prev_watch_) watch_dock_->show();
  if (account_dock_ && pc_prev_account_) account_dock_->show();
  if (bottom_dock_ && pc_prev_bottom_) bottom_dock_->show();
  if (statusBar() && pc_prev_status_) statusBar()->show();
  activateWindow();
}

// ---------------------------------------------------------------------------
// 持久化

void MainWindow::save_ui_state() {
  QSettings s;
  s.setValue("layout/geometry", saveGeometry());
  s.setValue("layout/state", saveState());
  s.setValue("layout/dock_state", saveState(1));
  s.setValue("ui/dark", dark_);
  s.setValue("ui/themeMode", theme_mode_);
  s.setValue("ui/up", up_color_.name());
  s.setValue("ui/down", down_color_.name());
  s.setValue("ui/flash", flash_enabled_);
  s.setValue("ui/thousands", thousands_);
  s.setValue("ui/gapMarker", gap_marker_);
  s.setValue("watch/symbol", chart_ ? chart_->symbol() : QStringLiteral("sh600519"));
  s.setValue("layout/preset", preset_combo_ ? preset_combo_->currentText() : QStringLiteral("日内"));
  save_groups();
}

void MainWindow::load_ui_state() {
  QSettings s;
  const bool restore_layout = s.value("ui/restoreLayout", true).toBool();
  const QString start_place = s.value("ui/startPlace", "work_day").toString();
  if (restore_layout) {
    const QByteArray geo = s.value("layout/geometry").toByteArray();
    if (!geo.isEmpty()) restoreGeometry(geo);
    const QByteArray state = s.value("layout/state").toByteArray();
    if (!state.isEmpty()) {
      restoreState(state, 1);
    } else {
      apply_preset(s.value("layout/preset", "日内").toString());
    }
  } else {
    QString preset = "日内";
    if (start_place == "work_research") preset = "研究";
    else if (start_place == "work_replay") preset = "回放";
    apply_preset(preset);
  }
  set_preset_combo(s.value("layout/preset", "日内").toString());
  const QString symbol = s.value("watch/symbol", "sh600519").toString();
  select_symbol(groups_.value(current_group_).contains(symbol) ? symbol : all_symbols().value(0, symbol));
}

void MainWindow::resizeEvent(QResizeEvent* event) {
  QMainWindow::resizeEvent(event);
  if (toast_host_) toast_host_->reposition();
  if (personal_center_ && pc_active_) personal_center_->setGeometry(rect());
}

void MainWindow::closeEvent(QCloseEvent* event) {
  save_ui_state();
  event->accept();
}
