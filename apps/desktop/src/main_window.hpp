#pragma once

#include <QHash>
#include <QMainWindow>
#include <QString>
#include <QStringList>
#include <QThread>

#include "candle_chart.hpp"
#include "events.hpp"
#include "sandbox_worker.hpp"

class QLabel;
class QLineEdit;
class QPushButton;
class QTableWidget;
class QTabWidget;

// 五区布局：顶栏 / 左侧自选 / 中央图表 / 右侧虚拟账户与决策 / 底部四页 + 状态栏。
// 界面只读展示工作线程事件；不提供任何真实报单入口。
class MainWindow : public QMainWindow {
  Q_OBJECT
 public:
  explicit MainWindow(QString data_root = QStringLiteral("data"), QWidget* parent = nullptr);
  ~MainWindow() override;

 signals:
  void decisionRunningChanged(bool running);
  void settingsChanged(const QString& cash, int slippageBps, int feeBps, const QString& minFee,
                       int fast, int slow, int lots);
  void detailRequested(const QString& decisionId);

 private slots:
  void on_quote(const QuoteEvent& ev);
  void on_bar(const BarEvent& ev);
  void on_decision(const QString& id, qint64 ts, const QString& symbol, const QString& action,
                   qint64 qty, const QString& model, const QString& reason);
  void on_fill(const QString& decisionId, qint64 ts, const QString& symbol, const QString& action,
               qint64 qty, qint64 priceRaw, qint64 feeRaw, qint64 pnlRaw);
  void on_sample(const QString& sampleId, qint64 ts, const QString& symbol, qint64 qty,
                 const QString& reason, qint64 pnlRaw);
  void on_account(qint64 cashRaw, qint64 realizedRaw, qint64 unrealizedRaw, qint64 equityRaw,
                  int sampleCount);
  void on_positions(const QStringList& rows);
  void on_status(const QString& message, bool liveOk);
  void on_log(const QString& message);
  void on_toggle_running();
  void on_watch_selected();
  void on_settings_applied(const QString& summary);
  void on_session_reset();
  void on_decision_detail(const QString& decisionId, const QString& text);

 private:
  QWidget* build_top_bar();
  QWidget* build_watchlist();
  QWidget* build_right_panel();
  QWidget* build_bottom_tabs();
  void build_status_bar();
  void apply_theme(bool dark);
  void append_log(const QString& text);
  void update_watch_row(const QuoteEvent& ev);

  QString data_root_;
  QThread thread_;
  SandboxWorker* worker_{nullptr};
  CandleChart* chart_{nullptr};
  QTableWidget* watch_{nullptr};
  QTableWidget* decision_table_{nullptr};
  QTableWidget* fill_table_{nullptr};
  QTableWidget* position_table_{nullptr};
  QTableWidget* log_table_{nullptr};
  QTabWidget* bottom_tabs_{nullptr};
  QLabel* live_label_{nullptr};
  QLabel* clock_label_{nullptr};
  QLabel* flags_label_{nullptr};
  QLabel* bars_label_{nullptr};
  QLabel* decision_state_label_{nullptr};
  QLabel* cash_label_{nullptr};
  QLabel* realized_label_{nullptr};
  QLabel* unrealized_label_{nullptr};
  QLabel* equity_label_{nullptr};
  QLabel* samples_label_{nullptr};
  QLabel* latest_reason_label_{nullptr};
  QLabel* model_label_{nullptr};
  QPushButton* running_button_{nullptr};
  QPushButton* theme_button_{nullptr};
  QLineEdit* cash_edit_{nullptr};
  QLineEdit* slippage_edit_{nullptr};
  QLineEdit* fee_edit_{nullptr};
  QLineEdit* fast_edit_{nullptr};
  QLineEdit* slow_edit_{nullptr};
  QLineEdit* lots_edit_{nullptr};

  bool dark_{true};
  bool running_{true};
  QHash<QString, qint64> prev_close_;
  QHash<QString, int> watch_row_;
  int flagged_count_{0};
  int bar_count_{0};
};
