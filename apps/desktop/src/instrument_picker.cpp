#include "instrument_picker.hpp"

#include <QAbstractItemView>
#include <QColor>
#include <QComboBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QTableWidget>
#include <QVBoxLayout>

#include <algorithm>
#include <utility>

namespace {

QString kind_label(const std::string& product) {
  if (product == "stock") return QStringLiteral("股票");
  if (product == "index") return QStringLiteral("指数");
  if (product == "etf") return QStringLiteral("ETF");
  return QString::fromStdString(product);
}

QString market_label(const std::string& exchange) {
  if (exchange == "SH") return QStringLiteral("上交所");
  if (exchange == "SZ") return QStringLiteral("深交所");
  if (exchange == "BJ") return QStringLiteral("北交所");
  return QString::fromStdString(exchange);
}

}  // namespace

InstrumentPickerDialog::InstrumentPickerDialog(std::vector<qft::market::Instrument> items,
                                               QStringList already_in_group,
                                               QString group_name, QWidget* parent)
    : QDialog(parent), items_(std::move(items)), existing_(std::move(already_in_group)) {
  setWindowTitle(QString("添加自选 · 当前分组「%1」").arg(group_name));
  resize(680, 560);
  setMinimumSize(560, 420);

  // 稳定排序：股票在前、指数在后，同类按代码。
  std::stable_sort(items_.begin(), items_.end(),
                   [](const qft::market::Instrument& a, const qft::market::Instrument& b) {
                     const int ka = a.product == "stock" ? 0 : 1;
                     const int kb = b.product == "stock" ? 0 : 1;
                     if (ka != kb) return ka < kb;
                     return a.code < b.code;
                   });

  auto* lay = new QVBoxLayout(this);
  lay->setContentsMargins(16, 14, 16, 12);
  lay->setSpacing(10);

  auto* intro = new QLabel(
      QString("勾选要加入「%1」的合约，支持按名称或代码搜索；只列出 config/instruments.csv "
              "中已登记的合约。")
          .arg(group_name),
      this);
  intro->setObjectName("mutedNote");
  intro->setWordWrap(true);
  lay->addWidget(intro);

  auto* filters = new QHBoxLayout();
  filters->setSpacing(8);
  search_ = new QLineEdit(this);
  search_->setObjectName("inputField");
  search_->setPlaceholderText("搜索名称或代码，如 茅台 / 600519 / 银行");
  search_->setClearButtonEnabled(true);
  search_->setMinimumHeight(30);
  filters->addWidget(search_, 1);

  kind_ = new QComboBox(this);
  kind_->addItem("全部", "all");
  kind_->addItem("股票", "stock");
  kind_->addItem("指数", "index");
  kind_->setMinimumHeight(30);
  filters->addWidget(kind_);
  lay->addLayout(filters);

  table_ = new QTableWidget(this);
  table_->setColumnCount(6);
  table_->setHorizontalHeaderLabels({"选择", "代码", "名称", "类别", "市场", "状态"});
  table_->setEditTriggers(QAbstractItemView::NoEditTriggers);
  table_->setSelectionBehavior(QAbstractItemView::SelectRows);
  table_->setSelectionMode(QAbstractItemView::SingleSelection);
  table_->setAlternatingRowColors(true);
  table_->verticalHeader()->setVisible(false);
  table_->verticalHeader()->setDefaultSectionSize(28);
  table_->setShowGrid(false);
  table_->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Fixed);
  table_->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Fixed);
  table_->horizontalHeader()->setSectionResizeMode(2, QHeaderView::Stretch);
  table_->horizontalHeader()->setSectionResizeMode(3, QHeaderView::Fixed);
  table_->horizontalHeader()->setSectionResizeMode(4, QHeaderView::Fixed);
  table_->horizontalHeader()->setSectionResizeMode(5, QHeaderView::Fixed);
  table_->setColumnWidth(0, 52);
  table_->setColumnWidth(1, 92);
  table_->setColumnWidth(3, 60);
  table_->setColumnWidth(4, 68);
  table_->setColumnWidth(5, 96);
  lay->addWidget(table_, 1);

  empty_label_ = new QLabel("没有匹配的合约，换个关键词或类别试试。", this);
  empty_label_->setObjectName("mutedNote");
  empty_label_->setAlignment(Qt::AlignCenter);
  empty_label_->hide();
  lay->addWidget(empty_label_);

  table_->setRowCount(static_cast<int>(items_.size()));
  for (int r = 0; r < static_cast<int>(items_.size()); ++r) {
    const auto& inst = items_[static_cast<std::size_t>(r)];
    const QString code = QString::fromStdString(inst.code);
    const bool in_group = existing_.contains(code);

    auto* check = new QTableWidgetItem();
    check->setFlags((in_group ? Qt::ItemIsEnabled : (Qt::ItemIsEnabled | Qt::ItemIsUserCheckable)));
    check->setCheckState(Qt::Unchecked);
    if (in_group) {
      // 已在当前分组：只读展示，不重复添加。
      check->setFlags(Qt::ItemIsEnabled);
    }
    table_->setItem(r, 0, check);
    table_->setItem(r, 1, new QTableWidgetItem(code));
    table_->setItem(r, 2, new QTableWidgetItem(QString::fromStdString(inst.name)));
    table_->setItem(r, 3, new QTableWidgetItem(kind_label(inst.product)));
    table_->setItem(r, 4, new QTableWidgetItem(market_label(inst.exchange)));
    table_->setItem(r, 5, new QTableWidgetItem(in_group ? QStringLiteral("已在当前分组") : QString()));
    if (in_group) {
      for (int c = 0; c < 6; ++c) {
        if (auto* item = table_->item(r, c)) item->setForeground(QColor(0x8b, 0x94, 0xa6));
      }
    }
  }

  auto* footer = new QHBoxLayout();
  count_label_ = new QLabel("已选 0 只", this);
  count_label_->setObjectName("mutedNote");
  footer->addWidget(count_label_);
  footer->addStretch(1);
  auto* cancel = new QPushButton("取消", this);
  cancel->setObjectName("ghostButton");
  footer->addWidget(cancel);
  confirm_button_ = new QPushButton("添加所选", this);
  confirm_button_->setEnabled(false);
  footer->addWidget(confirm_button_);
  lay->addLayout(footer);

  connect(cancel, &QPushButton::clicked, this, &QDialog::reject);
  connect(confirm_button_, &QPushButton::clicked, this, &QDialog::accept);
  connect(search_, &QLineEdit::textChanged, this, [this](const QString&) { apply_filter(); });
  connect(kind_, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
          [this](int) { apply_filter(); });
  connect(table_, &QTableWidget::itemChanged, this, [this](QTableWidgetItem* item) {
    if (item == nullptr || item->column() != 0) return;
    update_selection_state();
  });
  connect(table_, &QTableWidget::cellDoubleClicked, this, [this](int row, int col) {
    if (col != 0) toggle_row(row);
  });
  connect(search_, &QLineEdit::returnPressed, this, [this] {
    // 回车：只筛出一条可选合约时直接勾选/取消，否则聚焦列表。
    int visible = 0;
    int only_row = -1;
    for (int r = 0; r < table_->rowCount(); ++r) {
      if (!table_->isRowHidden(r)) {
        ++visible;
        only_row = r;
      }
    }
    if (visible == 1 && only_row >= 0) {
      toggle_row(only_row);
    } else {
      table_->setFocus();
    }
  });

  update_selection_state();
  table_->scrollToTop();
  search_->setFocus();
}

void InstrumentPickerDialog::toggle_row(int row) {
  auto* item = table_->item(row, 0);
  if (item == nullptr) return;
  if (!(item->flags() & Qt::ItemIsUserCheckable)) return;
  const QString code = table_->item(row, 1) ? table_->item(row, 1)->text() : QString();
  if (existing_.contains(code)) return;
  item->setCheckState(item->checkState() == Qt::Checked ? Qt::Unchecked : Qt::Checked);
}

void InstrumentPickerDialog::apply_filter() {
  const QString needle = search_ ? search_->text().trimmed() : QString();
  const QString kind = kind_ ? kind_->currentData().toString() : QStringLiteral("all");
  int visible = 0;
  for (int r = 0; r < table_->rowCount(); ++r) {
    const auto& inst = items_[static_cast<std::size_t>(r)];
    const QString code = QString::fromStdString(inst.code);
    const QString name = QString::fromStdString(inst.name);
    const QString prod = QString::fromStdString(inst.product);
    bool match = true;
    if (kind != "all" && prod != kind) match = false;
    if (match && !needle.isEmpty()) {
      match = code.contains(needle, Qt::CaseInsensitive) ||
              name.contains(needle, Qt::CaseInsensitive);
    }
    table_->setRowHidden(r, !match);
    if (match) ++visible;
  }
  if (empty_label_) empty_label_->setVisible(visible == 0);
  if (visible > 0) table_->scrollToTop();
}

void InstrumentPickerDialog::update_selection_state() {
  int checked = 0;
  for (int r = 0; r < table_->rowCount(); ++r) {
    auto* item = table_->item(r, 0);
    if (item == nullptr) continue;
    if ((item->flags() & Qt::ItemIsUserCheckable) && item->checkState() == Qt::Checked) ++checked;
  }
  if (count_label_) count_label_->setText(QString("已选 %1 只").arg(checked));
  if (confirm_button_) {
    confirm_button_->setEnabled(checked > 0);
    confirm_button_->setText(checked > 0 ? QString("添加所选（%1）").arg(checked)
                                         : QStringLiteral("添加所选"));
  }
}

QStringList InstrumentPickerDialog::selected_symbols() const {
  QStringList out;
  for (int r = 0; r < table_->rowCount(); ++r) {
    auto* item = table_->item(r, 0);
    if (item == nullptr) continue;
    if (!(item->flags() & Qt::ItemIsUserCheckable)) continue;
    if (item->checkState() != Qt::Checked) continue;
    if (auto* code = table_->item(r, 1)) out.push_back(code->text());
  }
  return out;
}
