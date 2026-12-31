#pragma once

#include <QDialog>
#include <QSet>
#include <QString>
#include <QStringList>

#include <vector>

#include "qft/market/instrument.hpp"

class QComboBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QTableWidget;

// 合约选择器：把已登记合约以「代码 / 名称 / 行业 / 市值 / 板块」列表展示，
// 支持按名称或代码搜索，并按主题、行业、市值区间、板块多维度组合筛选，
// 勾选多只一键加入当前自选分组。
class InstrumentPickerDialog : public QDialog {
  Q_OBJECT
 public:
  InstrumentPickerDialog(std::vector<qft::market::Instrument> items,
                         QStringList already_in_group, QString group_name, QWidget* parent = nullptr);

  [[nodiscard]] QStringList selected_symbols() const;

 private:
  void apply_filter();
  void update_selection_state();
  void toggle_row(int row);
  void reset_filters();
  void rebuild_rows();
  void sort_by_column(int column);

  std::vector<qft::market::Instrument> items_;
  QStringList existing_;
  QSet<QString> checked_codes_;
  int sort_column_{-1};
  Qt::SortOrder sort_order_{Qt::AscendingOrder};
  QTableWidget* table_{nullptr};
  QLineEdit* search_{nullptr};
  QComboBox* theme_{nullptr};
  QComboBox* industry_{nullptr};
  QComboBox* cap_{nullptr};
  QComboBox* board_{nullptr};
  QLabel* count_label_{nullptr};
  QLabel* empty_label_{nullptr};
  QPushButton* confirm_button_{nullptr};
  int matching_{0};
};
