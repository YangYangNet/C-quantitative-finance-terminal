#include "main_window.hpp"

#include <QDateTime>
#include <QDialog>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QMetaObject>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSplitter>
#include <QStatusBar>
#include <QTabWidget>
#include <QTableWidget>
#include <QTimeZone>
#include <QVBoxLayout>

#include <utility>

#include "qft/core/decimal.hpp"

namespace {

QString fmt_dec(qint64 raw, int decimals = 2) {
  return QString::fromStdString(qft::core::Decimal::from_raw(raw).to_string(decimals));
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

void prepend_row(QTableWidget* table, const QStringList& cols, int max_rows = 500) {
  table->insertRow(0);
  set_row(table, 0, cols);
  if (table->rowCount() > max_rows) table->removeRow(table->rowCount() - 1);
}

}  // namespace

MainWindow::MainWindow(QString data_root, QWidget* parent)
    : QMainWindow(parent), data_root_(std::move(data_root)) {
  setWindowTitle("QFT · 虚拟资金决策沙盒（真实价格 / 虚拟资金 / 不进市场）");
  resize(1440, 900);
  setMinimumSize(1100, 700);

  auto* central = new QWidget(this);
  auto* root = new QVBoxLayout(central);
  root->setContentsMargins(0, 0, 0, 0);
  root->setSpacing(0);
  root->addWidget(build_top_bar());

  auto* main_split = new QSplitter(Qt::Horizontal, central);
  main_split->addWidget(build_watchlist());
  chart_ = new CandleChart(main_split);
  chart_->set_symbol("sh600519");
  main_split->addWidget(chart_);
  main_split->addWidget(build_right_panel());
  main_split->setStretchFactor(0, 0);
  main_split->setStretchFactor(1, 1);
  main_split->setStretchFactor(2, 0);
  main_split->setSizes({236, 820, 320});

  auto* v_split = new QSplitter(Qt::Vertical, central);
  v_split->addWidget(main_split);
  v_split->addWidget(build_bottom_tabs());
  v_split->setStretchFactor(0, 1);
  v_split->setStretchFactor(1, 0);
  v_split->setSizes({660, 190});
  root->addWidget(v_split, 1);
  setCentralWidget(central);

  build_status_bar();
  apply_theme(true);

  worker_ = new SandboxWorker({"sh600519", "sz000001", "sh000001"}, data_root_);
  worker_->moveToThread(&thread_);
  connect(&thread_, &QThread::started, worker_, &SandboxWorker::begin);
  connect(this, &MainWindow::decisionRunningChanged, worker_,
          &SandboxWorker::setDecisionRunning, Qt::QueuedConnection);
  connect(this, &MainWindow::settingsChanged, worker_, &SandboxWorker::applySettings,
          Qt::QueuedConnection);
  connect(this, &MainWindow::detailRequested, worker_, &SandboxWorker::requestDecisionDetail,
          Qt::QueuedConnection);
  connect(worker_, &SandboxWorker::quoteEvent, this, &MainWindow::on_quote, Qt::QueuedConnection);
  connect(worker_, &SandboxWorker::barEvent, this, &MainWindow::on_bar, Qt::QueuedConnection);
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
  thread_.start();
}

MainWindow::~MainWindow() {
  if (worker_) {
    QMetaObject::invokeMethod(worker_, "shutdown", Qt::BlockingQueuedConnection);
  }
  thread_.quit();
  thread_.wait();
  delete worker_;
}

QWidget* MainWindow::build_top_bar() {
  auto* bar = new QWidget(this);
  bar->setObjectName("topBar");
  bar->setFixedHeight(56);
  auto* lay = new QHBoxLayout(bar);
  lay->setContentsMargins(14, 0, 14, 0);
  lay->setSpacing(12);

  auto* title = new QLabel("QFT 沙盒", bar);
  title->setObjectName("appTitle");
  lay->addWidget(title);

  auto* virtual_tag = new QLabel("虚拟资金 · 不进市场", bar);
  virtual_tag->setObjectName("virtualTag");
  lay->addWidget(virtual_tag);

  lay->addStretch(1);

  live_label_ = new QLabel("连接真实行情中…", bar);
  live_label_->setObjectName("liveLabel");
  lay->addWidget(live_label_);

  theme_button_ = new QPushButton("浅色主题", bar);
  theme_button_->setObjectName("ghostButton");
  connect(theme_button_, &QPushButton::clicked, this, [this] {
    dark_ = !dark_;
    apply_theme(dark_);
    theme_button_->setText(dark_ ? "浅色主题" : "深色主题");
  });
  lay->addWidget(theme_button_);
  return bar;
}

QWidget* MainWindow::build_watchlist() {
  auto* panel = new QWidget(this);
  panel->setObjectName("sidePanel");
  panel->setMinimumWidth(200);
  auto* lay = new QVBoxLayout(panel);
  lay->setContentsMargins(0, 0, 0, 0);
  lay->setSpacing(0);

  auto* header = new QLabel("自选 · 真实快照", panel);
  header->setObjectName("panelHeader");
  lay->addWidget(header);

  const QStringList symbols{"sh600519", "sz000001", "sh000001"};
  watch_ = make_table({"合约", "最新", "涨跌%"});
  watch_->setRowCount(static_cast<int>(symbols.size()));
  for (int i = 0; i < symbols.size(); ++i) {
    watch_row_[symbols[i]] = i;
    set_row(watch_, i, {symbols[i], "--", "--"});
  }
  watch_->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
  watch_->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Fixed);
  watch_->horizontalHeader()->setSectionResizeMode(2, QHeaderView::Fixed);
  watch_->setColumnWidth(1, 72);
  watch_->setColumnWidth(2, 62);
  connect(watch_, &QTableWidget::currentCellChanged, this, [this](int, int, int, int) {
    on_watch_selected();
  });
  lay->addWidget(watch_, 1);

  auto* note = new QLabel("涨红跌绿 · 点击切换图表标的\n不提供任何真实报单入口", panel);
  note->setObjectName("mutedNote");
  note->setWordWrap(true);
  note->setContentsMargins(10, 8, 10, 10);
  lay->addWidget(note);
  return panel;
}

QWidget* MainWindow::build_right_panel() {
  auto* panel = new QWidget(this);
  panel->setObjectName("sidePanel");
  panel->setMinimumWidth(280);
  auto* lay = new QVBoxLayout(panel);
  lay->setContentsMargins(14, 12, 14, 12);
  lay->setSpacing(8);

  auto* header = new QLabel("虚拟账户与决策", panel);
  header->setObjectName("panelHeader");
  lay->addWidget(header);

  auto* bank = new QLabel("虚拟 · 不进市场", panel);
  bank->setObjectName("virtualTag");
  lay->addWidget(bank);

  running_button_ = new QPushButton("■ 停止决策", panel);
  running_button_->setObjectName("primaryButton");
  connect(running_button_, &QPushButton::clicked, this, &MainWindow::on_toggle_running);
  lay->addWidget(running_button_);

  decision_state_label_ = new QLabel("决策：运行中", panel);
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

  model_label_ = new QLabel("模型 ma_cross · 初始资金 10000000.00 · 滑点 2bp · 手续费 3bp\n"
                            "参数 fast=5 slow=20 lots=100",
                            panel);
  model_label_->setObjectName("mutedNote");
  model_label_->setWordWrap(true);
  lay->addWidget(model_label_);

  auto* settings_title = new QLabel("实验设置（应用后归档上一轮并重启沙盒）", panel);
  settings_title->setObjectName("mutedNote");
  settings_title->setWordWrap(true);
  lay->addWidget(settings_title);

  auto* grid = new QWidget(panel);
  auto* gl = new QGridLayout(grid);
  gl->setContentsMargins(0, 0, 0, 0);
  gl->setHorizontalSpacing(4);
  gl->setVerticalSpacing(4);
  auto muted = [&](const QString& text) {
    auto* label = new QLabel(text, grid);
    label->setObjectName("mutedNote");
    return label;
  };
  auto field = [&](const QString& value) {
    auto* edit = new QLineEdit(value, grid);
    edit->setObjectName("inputField");
    edit->setFixedHeight(22);
    return edit;
  };
  cash_edit_ = field("10000000.00");
  slippage_edit_ = field("2");
  fee_edit_ = field("3");
  fast_edit_ = field("5");
  slow_edit_ = field("20");
  lots_edit_ = field("100");

  gl->addWidget(muted("初始资金"), 0, 0);
  gl->addWidget(cash_edit_, 0, 1, 1, 3);
  gl->addWidget(muted("滑点bp"), 1, 0);
  gl->addWidget(slippage_edit_, 1, 1);
  gl->addWidget(muted("手续费bp"), 1, 2);
  gl->addWidget(fee_edit_, 1, 3);
  gl->addWidget(muted("fast"), 2, 0);
  gl->addWidget(fast_edit_, 2, 1);
  gl->addWidget(muted("slow"), 2, 2);
  gl->addWidget(slow_edit_, 2, 3);
  gl->addWidget(muted("lots"), 3, 0);
  gl->addWidget(lots_edit_, 3, 1);
  auto* apply_button = new QPushButton("应用设置并重开", grid);
  apply_button->setObjectName("ghostButton");
  gl->addWidget(apply_button, 3, 2, 1, 2);
  lay->addWidget(grid);

  connect(apply_button, &QPushButton::clicked, this, [this] {
    bool ok_cash = false, ok_slip = false, ok_fee = false, ok_fast = false, ok_slow = false,
         ok_lots = false;
    const int slippage = slippage_edit_->text().toInt(&ok_slip);
    const int fee = fee_edit_->text().toInt(&ok_fee);
    const int fast = fast_edit_->text().toInt(&ok_fast);
    const int slow = slow_edit_->text().toInt(&ok_slow);
    const int lots = lots_edit_->text().toInt(&ok_lots);
    Q_UNUSED(ok_cash);
    if (!ok_slip || !ok_fee || !ok_fast || !ok_slow || !ok_lots ||
        cash_edit_->text().trimmed().isEmpty()) {
      append_log("设置输入无效：请检查初始资金/滑点/手续费/fast/slow/lots");
      return;
    }
    emit settingsChanged(cash_edit_->text().trimmed(), slippage, fee, "0.00", fast, slow, lots);
  });

  auto* reason_title = new QLabel("最近一次决策（双击决策行查看完整记录）", panel);
  reason_title->setObjectName("mutedNote");
  lay->addWidget(reason_title);

  latest_reason_label_ = new QLabel("暂无决策（等待真实 Bar 预热）", panel);
  latest_reason_label_->setObjectName("reasonLabel");
  latest_reason_label_->setWordWrap(true);
  latest_reason_label_->setAlignment(Qt::AlignTop | Qt::AlignLeft);
  latest_reason_label_->setMinimumHeight(60);
  lay->addWidget(latest_reason_label_, 1);

  return panel;
}

QWidget* MainWindow::build_bottom_tabs() {
  bottom_tabs_ = new QTabWidget(this);
  bottom_tabs_->setObjectName("bottomTabs");

  decision_table_ = make_table({"决策 ID", "时间", "合约", "动作", "数量", "模型", "理由"});
  fill_table_ = make_table({"决策 ID", "时间", "合约", "动作", "数量", "成交价", "费用", "盈亏"});
  position_table_ = make_table({"合约", "数量", "成本", "最新", "未实现盈亏"});
  log_table_ = make_table({"时间", "运行日志"});

  bottom_tabs_->addTab(decision_table_, "决策日志");
  bottom_tabs_->addTab(fill_table_, "虚拟成交");
  bottom_tabs_->addTab(position_table_, "持仓");
  bottom_tabs_->addTab(log_table_, "运行日志");
  connect(decision_table_, &QTableWidget::cellDoubleClicked, this, [this](int row, int) {
    if (auto* item = decision_table_->item(row, 0)) {
      emit detailRequested(item->text());
    }
  });
  return bottom_tabs_;
}

void MainWindow::build_status_bar() {
  auto* bar = statusBar();
  bar->setObjectName("statusBar");
  flags_label_ = new QLabel("标记：0", bar);
  bars_label_ = new QLabel("Bar：0", bar);
  clock_label_ = new QLabel("时钟：--:--:--", bar);
  bar->addPermanentWidget(new QLabel("状态：仅显示真实行情与虚拟结果", bar));
  bar->addPermanentWidget(flags_label_);
  bar->addPermanentWidget(bars_label_);
  bar->addPermanentWidget(clock_label_);
}

void MainWindow::apply_theme(bool dark) {
  const QString qss = dark
                          ? QStringLiteral(
                                "QMainWindow,QWidget{background:#12151b;color:#d7dce5;font-family:'Microsoft YaHei UI','Segoe UI';font-size:12px;}"
                                "#topBar{background:#161a22;border-bottom:1px solid #222731;}"
                                "#appTitle{font-size:15px;font-weight:600;color:#e8edf5;}"
                                "#virtualTag{background:#3a2420;color:#ff9f7a;border:1px solid #7a3a2a;border-radius:4px;padding:2px 8px;}"
                                "#liveLabel{color:#8fb6ff;}"
                                "#sidePanel{background:#161a22;}"
                                "#panelHeader{background:#1c212b;padding:8px 12px;color:#aab4c5;font-weight:600;}"
                                "#mutedNote{color:#8b94a6;}"
                                "#valueLabel{color:#e8edf5;font-family:Consolas,'Cascadia Mono';font-weight:600;}"
                                "#reasonLabel{background:#1b2029;border:1px solid #262c38;border-radius:4px;padding:6px;color:#c8d1e0;}"
                                "#stateLabel{color:#8fb6ff;}"
                                "QPushButton{background:#232a36;border:1px solid #323b4a;border-radius:4px;padding:5px 10px;color:#d7dce5;}"
                                "QPushButton:hover{background:#2b3442;}"
                                "#ghostButton{padding:4px 8px;}"
                                "#inputField{background:#12151b;border:1px solid #2c3442;border-radius:3px;color:#d7dce5;padding:1px 4px;}"
                                "#primaryButton{background:#2b4a7a;border-color:#3b62a0;font-weight:600;padding:8px 10px;}"
                                "#primaryButton:hover{background:#345a94;}"
                                "QTableWidget{background:#12151b;alternate-background-color:#161a22;gridline-color:#222731;}"
                                "QHeaderView::section{background:#1c212b;color:#aab4c5;border:0;border-right:1px solid #222731;padding:4px 6px;}"
                                "QTableWidget::item:selected{background:#26324a;}"
                                "QTabBar::tab{background:#1c212b;color:#aab4c5;padding:6px 18px;border:0;}"
                                "QTabBar::tab:selected{background:#12151b;color:#e8edf5;border-top:2px solid #4f8cff;}"
                                "QTabWidget::pane{border:0;border-top:1px solid #222731;}"
                                "QStatusBar{background:#161a22;border-top:1px solid #222731;color:#8b94a6;}"
                                "QSplitter::handle{background:#222731;}")
                          : QStringLiteral(
                                "QMainWindow,QWidget{background:#f4f6fa;color:#1f2430;font-family:'Microsoft YaHei UI','Segoe UI';font-size:12px;}"
                                "#topBar{background:#ffffff;border-bottom:1px solid #d8dee9;}"
                                "#appTitle{font-size:15px;font-weight:600;color:#12151b;}"
                                "#virtualTag{background:#fff0e8;color:#b5471f;border:1px solid #f0c0a8;border-radius:4px;padding:2px 8px;}"
                                "#liveLabel{color:#1f5fbf;}"
                                "#sidePanel{background:#ffffff;}"
                                "#panelHeader{background:#e9edf4;padding:8px 12px;color:#3b4455;font-weight:600;}"
                                "#mutedNote{color:#657085;}"
                                "#valueLabel{color:#12151b;font-family:Consolas,'Cascadia Mono';font-weight:600;}"
                                "#reasonLabel{background:#f7f9fc;border:1px solid #d8dee9;border-radius:4px;padding:6px;color:#2a3242;}"
                                "#stateLabel{color:#1f5fbf;}"
                                "QPushButton{background:#eef1f6;border:1px solid #cbd3e0;border-radius:4px;padding:5px 10px;color:#1f2430;}"
                                "QPushButton:hover{background:#e2e8f1;}"
                                "#inputField{background:#ffffff;border:1px solid #cbd3e0;border-radius:3px;color:#1f2430;padding:1px 4px;}"
                                "#primaryButton{background:#2b5fbf;border-color:#2b5fbf;color:#ffffff;font-weight:600;padding:8px 10px;}"
                                "#primaryButton:hover{background:#2452a6;}"
                                "QTableWidget{background:#ffffff;alternate-background-color:#f7f9fc;gridline-color:#e2e7ef;}"
                                "QHeaderView::section{background:#e9edf4;color:#3b4455;border:0;border-right:1px solid #d8dee9;padding:4px 6px;}"
                                "QTableWidget::item:selected{background:#dbe6fb;}"
                                "QTabBar::tab{background:#e9edf4;color:#3b4455;padding:6px 18px;border:0;}"
                                "QTabBar::tab:selected{background:#ffffff;color:#12151b;border-top:2px solid #2b5fbf;}"
                                "QTabWidget::pane{border:0;border-top:1px solid #d8dee9;}"
                                "QStatusBar{background:#ffffff;border-top:1px solid #d8dee9;color:#657085;}"
                                "QSplitter::handle{background:#d8dee9;}");
  setStyleSheet(qss);
}

void MainWindow::on_toggle_running() {
  running_ = !running_;
  running_button_->setText(running_ ? "■ 停止决策" : "▶ 开始决策");
  decision_state_label_->setText(running_ ? "决策：运行中" : "决策：已停止 · 持仓继续盯市");
  emit decisionRunningChanged(running_);
}

void MainWindow::on_watch_selected() {
  const int row = watch_->currentRow();
  if (row < 0) return;
  const auto* item = watch_->item(row, 0);
  if (!item) return;
  chart_->set_symbol(item->text());
}

void MainWindow::update_watch_row(const QuoteEvent& ev) {
  const auto it = watch_row_.find(ev.symbol);
  if (it == watch_row_.end()) return;
  const int row = it.value();
  if (ev.prev_close_raw > 0) prev_close_[ev.symbol] = ev.prev_close_raw;
  const qint64 base = prev_close_.value(ev.symbol, 0);
  QString pct = "--";
  if (base > 0) {
    const double change = (static_cast<double>(ev.last_raw) - static_cast<double>(base)) /
                          static_cast<double>(base) * 100.0;
    pct = QString("%1%2%").arg(change >= 0 ? "+" : "").arg(change, 0, 'f', 2);
  }
  auto* last_item = watch_->item(row, 1);
  auto* pct_item = watch_->item(row, 2);
  if (!last_item || !pct_item) return;
  last_item->setText(fmt_dec(ev.last_raw));
  pct_item->setText(pct);
  const QColor color = (base > 0 && ev.last_raw >= base) ? QColor(0xe5, 0x48, 0x4d)
                                                         : QColor(0x30, 0xa4, 0x6c);
  last_item->setForeground(color);
  pct_item->setForeground(color);
}

void MainWindow::on_quote(const QuoteEvent& ev) {
  update_watch_row(ev);
  clock_label_->setText("时钟：" + fmt_time(ev.ts));
  if (ev.quality != 0) {
    ++flagged_count_;
    flags_label_->setText(QString("标记：%1").arg(flagged_count_));
  }
}

void MainWindow::on_bar(const BarEvent& ev) {
  chart_->add_bar(ev);
  ++bar_count_;
  bars_label_->setText(QString("Bar：%1").arg(bar_count_));
}

void MainWindow::on_decision(const QString& id, qint64 ts, const QString& symbol,
                             const QString& action, qint64 qty, const QString& model,
                             const QString& reason) {
  prepend_row(decision_table_, {id, fmt_time(ts), symbol, action, QString::number(qty), model,
                                reason});
  latest_reason_label_->setText(QString("%1 %2 %3 x%4\n%5").arg(id, action, symbol).arg(qty).arg(
      reason));
  append_log(QString("决策 %1 %2 %3 x%4 %5").arg(id, action, symbol).arg(qty).arg(reason));
}

void MainWindow::on_fill(const QString& decisionId, qint64 ts, const QString& symbol,
                         const QString& action, qint64 qty, qint64 priceRaw, qint64 feeRaw,
                         qint64 pnlRaw) {
  prepend_row(fill_table_, {decisionId, fmt_time(ts), symbol, action, QString::number(qty),
                            fmt_dec(priceRaw), fmt_dec(feeRaw, 4), fmt_dec(pnlRaw)});
  chart_->add_marker(symbol, ts, priceRaw, action == "BUY");
}

void MainWindow::on_sample(const QString& sampleId, qint64 ts, const QString& symbol, qint64 qty,
                           const QString& reason, qint64 pnlRaw) {
  (void)ts;
  append_log(QString("抛出样本 %1 %2 x%3 已实现=%4 %5")
                 .arg(sampleId, symbol)
                 .arg(qty)
                 .arg(fmt_dec(pnlRaw), reason));
}

void MainWindow::on_account(qint64 cashRaw, qint64 realizedRaw, qint64 unrealizedRaw,
                            qint64 equityRaw, int sampleCount) {
  cash_label_->setText(fmt_dec(cashRaw));
  realized_label_->setText(fmt_dec(realizedRaw));
  unrealized_label_->setText(fmt_dec(unrealizedRaw));
  equity_label_->setText(fmt_dec(equityRaw));
  samples_label_->setText(QString::number(sampleCount));
  const auto color_for = [this](qint64 raw) {
    return raw >= 0 ? (dark_ ? "#e5484d" : "#c0362c") : (dark_ ? "#30a46c" : "#1f8a55");
  };
  realized_label_->setStyleSheet(QString("color:%1;").arg(color_for(realizedRaw)));
  unrealized_label_->setStyleSheet(QString("color:%1;").arg(color_for(unrealizedRaw)));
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
}

void MainWindow::on_log(const QString& message) {
  append_log(message);
}

void MainWindow::append_log(const QString& text) {
  prepend_row(log_table_, {QDateTime::currentDateTime().toString("HH:mm:ss"), text}, 1000);
}

void MainWindow::on_settings_applied(const QString& summary) {
  if (model_label_) model_label_->setText("模型 ma_cross\n" + summary);
  append_log("设置已应用: " + summary);
}

void MainWindow::on_session_reset() {
  decision_table_->setRowCount(0);
  fill_table_->setRowCount(0);
  position_table_->setRowCount(0);
  if (chart_) chart_->clear_markers();
  append_log("沙盒已按新设置重启（停机期间不补算，旧轮已归档）");
}

void MainWindow::on_decision_detail(const QString& decisionId, const QString& text) {
  QDialog dialog(this);
  dialog.setWindowTitle("决策详情 · " + decisionId);
  dialog.resize(760, 460);
  auto* layout = new QVBoxLayout(&dialog);
  auto* view = new QPlainTextEdit(&dialog);
  view->setReadOnly(true);
  view->setPlainText(text);
  layout->addWidget(view);
  dialog.exec();
}
