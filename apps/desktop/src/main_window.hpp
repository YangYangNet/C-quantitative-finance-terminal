#pragma once

#include <QColor>
#include <QHash>
#include <QMainWindow>
#include <QMap>
#include <QPair>
#include <QString>
#include <QStringList>
#include <QThread>
#include <QVector>

#include <functional>

#include "candle_chart.hpp"
#include "command_palette.hpp"
#include "events.hpp"
#include "sandbox_worker.hpp"

class QAbstractButton;
class QCheckBox;
class QCloseEvent;
class QComboBox;
class QDockWidget;
class QFormLayout;
class QFrame;
class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QPushButton;
class QResizeEvent;
class QScrollArea;
class QTabWidget;
class QTableWidget;
class QTimer;
class QToolBar;
class QWidget;
class CommandPalette;
class EquityCurve;
class ToastHost;
class PersonalCenterPage;

// 五区工作台（顶栏 / 左自选 / 中央图表 / 右虚拟账户与决策 / 底部面板）+ 状态栏。
// 面板为可浮动/停靠的 Dock；界面只读展示后端事件，不提供任何真实报单入口。
class MainWindow : public QMainWindow {
  Q_OBJECT
 public:
  explicit MainWindow(QString data_root = QStringLiteral("data"), QWidget* parent = nullptr);
  ~MainWindow() override;

  // 打开合约选择器（可视化列表），把勾选的合约批量加入当前分组。
  void open_symbol_picker();
  // 打开个人中心页面（覆盖在工作区之上）；tab 取 overview/preferences/trading/storage/about。
  void open_personal_center(const QString& tab = QStringLiteral("overview"));

 signals:
  void decisionRunningChanged(bool running);
  void settingsChanged(const SettingsRequest& req);
  void symbolsChanged(const QStringList& symbols);
  void recordingChanged(bool on);
  void detailRequested(const QString& decisionId);

 protected:
  void closeEvent(QCloseEvent* event) override;
  void resizeEvent(QResizeEvent* event) override;

 private slots:
  void on_quote(const QuoteEvent& ev);
  void on_bar(const BarEvent& ev);
  void on_history(const HistoryEvent& ev);
  void on_decision(const QString& id, qint64 ts, const QString& symbol, const QString& action,
                   qint64 qty, const QString& model, const QString& reason);
  void on_fill(const QString& decisionId, qint64 ts, const QString& symbol, const QString& action,
               qint64 qty, qint64 priceRaw, qint64 feeRaw, qint64 pnlRaw);
  void on_sample(const QString& sampleId, const QString& decisionId, qint64 ts,
                 const QString& symbol, qint64 qty, qint64 priceRaw, const QString& reason,
                 qint64 pnlRaw);
  void on_account(qint64 cashRaw, qint64 realizedRaw, qint64 unrealizedRaw, qint64 equityRaw,
                  int sampleCount);
  void on_positions(const QStringList& rows);
  void on_status(const QString& message, bool liveOk);
  void on_log(const QString& message);
  void on_toggle_running();
  void on_watch_selected();
  void on_apply_settings();
  void on_settings_applied(const QString& summary);
  void on_session_reset();
  void on_decision_detail(const QString& decisionId, const QString& text);
  void on_experiment_archived(const QString& experimentId, const QString& dir);
  void on_stats(int qualityFlags, int gaps, bool recording, int pending, qint64 latencyMs);
  void on_marker_clicked(const QString& decisionId);
  void on_command_chosen(const QString& id);

 private:
  // 构建
  QWidget* build_top_bar();
  QWidget* build_watchlist();
  QWidget* build_right_panel();
  QWidget* build_bottom_tabs();
  QWidget* build_error_banner();
  QWidget* make_table_panel(QTableWidget* table, const QString& filter_placeholder,
                            QLineEdit** filter_out, QLineEdit** search_out, bool with_search);
  void build_status_bar();
  void build_palette();
  void register_commands();
  void rebuild_param_form(const QString& model);
  void refresh_icons();

  // 行为
  void apply_theme(bool dark);
  void apply_palette();
  void update_watch_row(const QuoteEvent& ev);
  void recolor_watch();
  void reload_watch_tabs();
  void reload_watch_table();
  void save_groups();
  void load_groups();
  void sync_worker_symbols();
  void add_symbol_to_group(const QString& raw);
  void remove_selected_symbol();
  void move_symbol_row(int from, int to);
  void select_symbol(const QString& symbol);
  void open_palette();
  void run_command(const QString& id);
  QVector<PaletteItem> palette_items() const;
  void apply_preset(const QString& name);
  void save_session_settings();
  void load_session_settings();
  void save_ui_state();
  void load_ui_state();
  [[nodiscard]] bool system_prefers_dark() const;
  void set_theme_mode(const QString& mode);
  void apply_settings_to_controls(const SettingsRequest& req);
  void refresh_account_snapshot();
  PersonalCenterPage* ensure_personal_center();
  void close_personal_center();
  void reload_experiments();
  void update_experiment_comparability();
  void update_experiment_detail();
  void copy_selected(QTableWidget* table);
  void filter_table(QTableWidget* table, const QString& text);
  void open_chart_settings();
  void cycle_preset();
  void set_preset_combo(const QString& name);
  [[nodiscard]] SettingsRequest collect_settings() const;
  [[nodiscard]] QString assumption_summary() const;
  [[nodiscard]] QString fmt_time(qint64 ts_ns) const;
  [[nodiscard]] QString fmt_dec(qint64 raw, int decimals = 2) const;
  void append_log(const QString& text);
  void toast(const QString& text);
  [[nodiscard]] QStringList all_symbols() const;
  [[nodiscard]] const QString& current_group() const;

  struct Command {
    QString id;
    QString title;
    QString hint;
    QString shortcut;
    std::function<void()> run;
  };
  struct ExpEntry {
    QString id;
    QString comparability;
    QString model;
    QString version;
    QString params;
    QString cash;
    QString assumptions;
    int fills{0};
    int samples{0};
    QString realized;
    QString verdict;
    QString comparabilityKey;
    QString detail;
  };

  QString data_root_;
  QThread thread_;
  SandboxWorker* worker_{nullptr};
  SettingsRequest settings_;

  // 主题/颜色
  bool dark_{true};
  QString theme_mode_{QStringLiteral("dark")};
  QColor up_color_{0xe5, 0x48, 0x4d};
  QColor down_color_{0x30, 0xa4, 0x6c};
  bool flash_enabled_{false};
  bool thousands_{true};
  bool gap_marker_{true};
  QVector<QPair<QAbstractButton*, QString>> icon_buttons_;

  // 个人中心覆盖页与进入前的面板可见性
  PersonalCenterPage* personal_center_{nullptr};
  bool pc_active_{false};
  bool pc_prev_toolbar_{true};
  bool pc_prev_watch_{true};
  bool pc_prev_account_{true};
  bool pc_prev_bottom_{true};
  bool pc_prev_status_{true};
  bool pc_prev_central_{true};
  QPushButton* avatar_button_{nullptr};

  // 面板与控件
  CandleChart* chart_{nullptr};
  QToolBar* top_toolbar_{nullptr};
  QDockWidget* watch_dock_{nullptr};
  QDockWidget* account_dock_{nullptr};
  QDockWidget* bottom_dock_{nullptr};
  QWidget* error_banner_{nullptr};
  QLabel* error_label_{nullptr};
  QComboBox* preset_combo_{nullptr};
  QLabel* live_label_{nullptr};
  QPushButton* command_button_{nullptr};
  QPushButton* theme_button_{nullptr};
  QPushButton* settings_button_{nullptr};
  QPushButton* running_button_{nullptr};

  QTabWidget* watch_tabs_{nullptr};
  QTableWidget* watch_{nullptr};
  QLabel* watch_empty_note_{nullptr};
  QLabel* account_summary_label_{nullptr};
  QLabel* decision_state_label_{nullptr};
  QLabel* cash_label_{nullptr};
  QLabel* realized_label_{nullptr};
  QLabel* unrealized_label_{nullptr};
  QLabel* equity_label_{nullptr};
  QLabel* samples_label_{nullptr};
  QLabel* model_label_{nullptr};
  QLabel* latest_reason_label_{nullptr};
  EquityCurve* equity_curve_{nullptr};
  QComboBox* model_combo_{nullptr};
  QComboBox* timeframe_combo_{nullptr};
  QComboBox* pricing_combo_{nullptr};
  QComboBox* adjust_combo_{nullptr};
  QLineEdit* cash_edit_{nullptr};
  QLineEdit* min_fee_edit_{nullptr};
  QLineEdit* slippage_edit_{nullptr};
  QLineEdit* fee_edit_{nullptr};
  QLineEdit* volume_cap_edit_{nullptr};
  QFormLayout* param_form_{nullptr};
  QWidget* param_host_{nullptr};
  QMap<QString, QLineEdit*> param_edits_;
  QPushButton* apply_button_{nullptr};

  QTabWidget* bottom_tabs_{nullptr};
  QWidget* decision_panel_{nullptr};
  QWidget* fill_panel_{nullptr};
  QWidget* sample_panel_{nullptr};
  QWidget* position_panel_{nullptr};
  QWidget* experiment_panel_{nullptr};
  QWidget* log_panel_{nullptr};
  QTableWidget* decision_table_{nullptr};
  QTableWidget* fill_table_{nullptr};
  QTableWidget* sample_table_{nullptr};
  QTableWidget* position_table_{nullptr};
  QTableWidget* experiment_table_{nullptr};
  QTableWidget* log_table_{nullptr};
  QPlainTextEdit* experiment_detail_{nullptr};
  QLineEdit* decision_filter_{nullptr};
  QLineEdit* decision_search_{nullptr};
  QLineEdit* fill_filter_{nullptr};
  QLineEdit* sample_filter_{nullptr};
  QLineEdit* log_filter_{nullptr};
  QVector<ExpEntry> experiments_;
  QString selected_experiment_;

  // 状态栏
  QLabel* status_queue_label_{nullptr};
  QLabel* status_gap_label_{nullptr};
  QLabel* status_flag_label_{nullptr};
  QLabel* status_record_label_{nullptr};
  QLabel* status_fps_label_{nullptr};
  QLabel* status_mem_label_{nullptr};
  QLabel* status_clock_label_{nullptr};
  QTimer* stats_timer_{nullptr};

  ToastHost* toast_host_{nullptr};
  CommandPalette* palette_{nullptr};
  QVector<Command> commands_;

  // 数据状态
  QMap<QString, QStringList> groups_;
  QString current_group_;
  QStringList group_order_;
  QHash<QString, QString> instrument_names_;
  QHash<QString, double> adjust_factors_;
  QHash<QString, qint64> prev_close_;
  QHash<QString, qint64> last_price_;
  QHash<QString, int> watch_row_;  // 当前组可见行
  bool running_{false};
  bool live_ok_{true};
  bool recording_{false};
  int flagged_count_{0};
  int gap_count_{0};
  int bar_count_{0};
  bool experiment_tab_dirty_{true};

  // 最近一次账户快照（千分位/配色切换时用于刷新标签）
  bool has_account_snapshot_{false};
  qint64 last_cash_raw_{0};
  qint64 last_realized_raw_{0};
  qint64 last_unrealized_raw_{0};
  qint64 last_equity_raw_{0};
  int last_sample_count_{0};
};
