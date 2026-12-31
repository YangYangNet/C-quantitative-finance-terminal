#pragma once

#include <QColor>
#include <QString>
#include <QVector>
#include <QWidget>

#include "events.hpp"

class QComboBox;
class QFrame;
class QGridLayout;
class QHBoxLayout;
class QLabel;
class QLineEdit;
class QPushButton;
class QScrollArea;
class QStackedWidget;
class QTimer;
class QVBoxLayout;
class ToggleSwitch;
class UsageBar;

// 个人中心页面：本地档案、实验概览、偏好设置、默认交易与模型配置、
// 数据与存储维护、关于与风险声明。覆盖在主窗口之上，不改变工作区自身状态。
class PersonalCenterPage : public QWidget {
  Q_OBJECT
 public:
  explicit PersonalCenterPage(QString data_root, QWidget* parent = nullptr);

  // 用工作台当前设置刷新「交易与模型」表单和概览摘要。
  void set_defaults(const SettingsRequest& defaults);
  void show_tab(const QString& tab);
  void reload_preferences();
  void refresh_all();
  void set_live_status(const QString& text, bool ok);
  void apply_theme(bool dark, const QColor& up, const QColor& down);

 signals:
  void backRequested();
  void openExperimentsRequested();
  void themeModeChanged(const QString& mode);
  void colorSchemeChanged(bool redUp);
  void flashChanged(bool enabled);
  void thousandsChanged(bool enabled);
  void gapMarkerChanged(bool enabled);
  void defaultsSaved(const SettingsRequest& req);
  void experimentsChanged();
  void logMessage(const QString& text);

 protected:
  void resizeEvent(QResizeEvent* event) override;

 private:
  struct ExpSummary {
    QString id;
    QString params;
    QString model;
    QString verdict;
    int decisions{0};
    int fills{0};
    int samples{0};
    QString modified;
    qint64 modifiedMs{0};
  };
  struct Totals {
    int rounds{0};
    int decisions{0};
    int fills{0};
    int rejections{0};
    int samples{0};
    qint64 realizedRaw{0};
  };
  struct StorageInfo {
    qint64 expBytes{0};
    qint64 lakeBytes{0};
    qint64 logBytes{0};
    int expCount{0};
    int shardCount{0};
    int logFiles{0};
  };
  struct IconBinding {
    QPushButton* button{nullptr};
    QString name;
    QString colorKey;  // muted / text / white / danger / accent
  };

  void build_ui();
  QWidget* build_top_bar();
  QWidget* build_rail();
  QWidget* build_overview();
  QWidget* build_preferences();
  QWidget* build_trading();
  QWidget* build_storage();
  QWidget* build_about();
  void register_icon(QPushButton* button, const QString& name, const QString& colorKey);
  void refresh_icons();

  void refresh_profile();
  void refresh_trading_form();
  void fill_trading_form(const SettingsRequest& req, const QString& adjust);
  // 按当前模型的 ParamSchema 动态生成参数输入框（新模型登记后自动出现）。
  void rebuild_param_fields(const QString& model, const QMap<QString, QString>& values);
  void refresh_summary();
  void refresh_archive();
  void refresh_storage();
  void apply_pnl_style();
  void edit_nickname();
  void save_trading_defaults();
  void reset_trading_form();
  void toast(const QString& text);

  void action_open_data();
  void action_export_all();
  void action_backup();
  void action_restore();
  void action_prune_lake();
  void action_verify();
  void action_delete_all();

  [[nodiscard]] QString data_abs() const;
  [[nodiscard]] QString experiments_abs() const;
  [[nodiscard]] QString lake_abs() const;
  [[nodiscard]] QString logs_abs() const;

  QString data_root_;
  SettingsRequest defaults_;
  bool dark_{true};
  bool thousands_{true};
  QColor up_color_{0xe5, 0x48, 0x4d};
  QColor down_color_{0x30, 0xa4, 0x6c};
  qint64 total_realized_raw_{0};
  bool live_ok_{true};
  QString live_text_{QStringLiteral("真实行情 · 实时接入")};

  QLabel* live_label_{nullptr};
  QLabel* name_label_{nullptr};
  QLabel* id_chip_{nullptr};
  QStackedWidget* stack_{nullptr};
  QVector<QPushButton*> nav_buttons_;
  QVector<IconBinding> icon_bindings_;

  // 概览
  QLabel* stat_rounds_{nullptr};
  QLabel* stat_decisions_{nullptr};
  QLabel* stat_decisions_sub_{nullptr};
  QLabel* stat_samples_{nullptr};
  QLabel* stat_pnl_{nullptr};
  QVBoxLayout* recent_layout_{nullptr};
  QLabel* sum_cash_{nullptr};
  QLabel* sum_model_{nullptr};
  QLabel* sum_assumptions_{nullptr};
  QLabel* sum_pricing_{nullptr};
  QLabel* sum_timeframe_{nullptr};
  QLabel* ov_data_path_{nullptr};
  QLabel* ov_store_total_{nullptr};
  QLabel* ov_store_exp_{nullptr};
  QLabel* ov_store_lake_{nullptr};

  // 偏好设置
  QPushButton* theme_dark_btn_{nullptr};
  QPushButton* theme_light_btn_{nullptr};
  QPushButton* theme_system_btn_{nullptr};
  QPushButton* up_cn_btn_{nullptr};
  QPushButton* up_us_btn_{nullptr};
  ToggleSwitch* flash_switch_{nullptr};
  ToggleSwitch* thousands_switch_{nullptr};
  ToggleSwitch* gap_switch_{nullptr};
  ToggleSwitch* restore_switch_{nullptr};
  QVector<ToggleSwitch*> switches_;
  QComboBox* start_combo_{nullptr};

  // 交易与模型
  QLineEdit* f_cash_{nullptr};
  QLineEdit* f_slip_{nullptr};
  QLineEdit* f_fee_{nullptr};
  QLineEdit* f_minfee_{nullptr};
  QLineEdit* f_vol_{nullptr};
  QComboBox* f_pricing_{nullptr};
  QComboBox* f_model_{nullptr};
  QLabel* f_version_{nullptr};
  QWidget* param_host_{nullptr};
  QGridLayout* param_grid_{nullptr};
  QMap<QString, QLineEdit*> param_edits_;
  ToggleSwitch* lot_switch_{nullptr};
  ToggleSwitch* t1_switch_{nullptr};
  ToggleSwitch* limit_switch_{nullptr};
  QComboBox* f_timeframe_{nullptr};
  QComboBox* f_adjust_{nullptr};

  // 数据与存储
  QLabel* st_total_{nullptr};
  QLabel* st_exp_{nullptr};
  QLabel* st_lake_{nullptr};
  QLabel* st_log_{nullptr};
  QLabel* st_data_path_{nullptr};
  QLabel* st_exp_path_{nullptr};
  QLabel* st_lake_path_{nullptr};
  QLabel* st_log_path_{nullptr};
  QLabel* st_backup_{nullptr};
  UsageBar* usage_bar_{nullptr};

  // 关于
  QLabel* about_model_{nullptr};
  QLabel* about_logo_{nullptr};
  QVector<QPushButton*> primary_buttons_;

  // 轻提示
  QLabel* pc_toast_{nullptr};
  QTimer* toast_timer_{nullptr};
};
