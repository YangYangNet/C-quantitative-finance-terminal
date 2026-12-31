#pragma once

#include <QDialog>
#include <QString>
#include <QStringList>

#include <vector>

#include "qft/market/instrument.hpp"

class QComboBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QTableWidget;

// 合约选择器：把已登记合约以「代码 / 名称 / 类别 / 市场」列表展示，
// 支持按名称或代码搜索、按股票/指数筛选、勾选多只一键加入当前自选分组。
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

  std::vector<qft::market::Instrument> items_;
  QStringList existing_;
  QTableWidget* table_{nullptr};
  QLineEdit* search_{nullptr};
  QComboBox* kind_{nullptr};
  QLabel* count_label_{nullptr};
  QLabel* empty_label_{nullptr};
  QPushButton* confirm_button_{nullptr};
};
