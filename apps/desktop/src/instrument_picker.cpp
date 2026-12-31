#include "instrument_picker.hpp"

#include <QAbstractItemView>
#include <QColor>
#include <QComboBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QPushButton>
#include <QSignalBlocker>
#include <QTableWidget>
#include <QVBoxLayout>

#include <algorithm>
#include <utility>

namespace {

enum class CapTier { all, mega, large, mid, small };

QString kind_label(const std::string& product) {
  if (product == "stock") return QStringLiteral("股票");
  if (product == "index") return QStringLiteral("指数");
  if (product == "etf") return QStringLiteral("ETF");
  return QString::fromStdString(product);
}

// 板块由代码规则推导，不依赖额外列。
QString board_of(const qft::market::Instrument& inst) {
  const std::string& code = inst.code;
  if (inst.product == "index") return QStringLiteral("指数");
  if (code.rfind("sh688", 0) == 0) return QStringLiteral("科创板");
  if (code.rfind("sz300", 0) == 0 || code.rfind("sz301", 0) == 0) return QStringLiteral("创业板");
  if (inst.exchange == "SH") return QStringLiteral("沪市主板");
  if (inst.exchange == "SZ") return QStringLiteral("深市主板");
  if (inst.exchange == "BJ") return QStringLiteral("北交所");
  return QString::fromStdString(inst.exchange);
}

// 主题：把申万一级行业归到更直观的大板块，方便用户按“科技/消费/新能源”等筛选。
QString theme_of(const std::string& industry) {
  if (industry == "电子" || industry == "计算机" || industry == "通信" ||
      industry == "传媒") {
    return QStringLiteral("科技");
  }
  if (industry == "银行" || industry == "非银金融" || industry == "综合金融") {
    return QStringLiteral("金融");
  }
  if (industry == "食品饮料" || industry == "家用电器" || industry == "商贸零售" ||
      industry == "农林牧渔" || industry == "社会服务" || industry == "纺织服饰" ||
      industry == "汽车" || industry == "轻工制造" || industry == "美容护理") {
    return QStringLiteral("消费");
  }
  if (industry == "医药生物") return QStringLiteral("医药");
  if (industry == "电力设备") return QStringLiteral("新能源");
  if (industry == "石油石化" || industry == "煤炭" || industry == "有色金属" ||
      industry == "基础化工" || industry == "钢铁" || industry == "建筑材料" ||
      industry == "建筑装饰" || industry == "房地产" || industry == "机械设备" ||
      industry == "国防军工" || industry == "综合") {
    return QStringLiteral("周期");
  }
  if (industry == "公用事业" || industry == "交通运输" || industry == "环保") {
    return QStringLiteral("公用事业与交通");
  }
  return QString();
}

CapTier tier_of(double cap_yi) {
  if (cap_yi >= 5000.0) return CapTier::mega;
  if (cap_yi >= 1000.0) return CapTier::large;
  if (cap_yi >= 300.0) return CapTier::mid;
  if (cap_yi > 0.0) return CapTier::small;
  return CapTier::all;
}

QString cap_text(double cap_yi) {
  if (cap_yi <= 0.0) return QStringLiteral("—");
  return QLocale(QLocale::Chinese, QLocale::China)
             .toString(static_cast<qlonglong>(cap_yi + 0.5)) +
         " 亿";
}

}  // namespace

InstrumentPickerDialog::InstrumentPickerDialog(std::vector<qft::market::Instrument> items,
                                               QStringList already_in_group,
                                               QString group_name, QWidget* parent)
    : QDialog(parent), items_(std::move(items)), existing_(std::move(already_in_group)) {
  setWindowTitle(QString("添加自选 · 当前分组「%1」").arg(group_name));
  resize(920, 620);
  setMinimumSize(800, 500);

  // 稳定排序：沪市 → 深市 → 北交所 → 指数，各自按代码。
  auto group_rank = [](const qft::market::Instrument& inst) {
    if (inst.product == "index") return 3;
    if (inst.exchange == "SH") return 0;
    if (inst.exchange == "SZ") return 1;
    return 2;
  };
  std::stable_sort(items_.begin(), items_.end(),
                   [&](const qft::market::Instrument& a, const qft::market::Instrument& b) {
                     const int ra = group_rank(a);
                     const int rb = group_rank(b);
                     if (ra != rb) return ra < rb;
                     return a.code < b.code;
                   });

  auto* lay = new QVBoxLayout(this);
  lay->setContentsMargins(16, 14, 16, 12);
  lay->setSpacing(9);

  auto* intro = new QLabel(
      QString("勾选要加入「%1」的合约；可按名称/代码搜索，并叠加主题、行业、市值、板块筛选"
              "（只列出 config/instruments.csv 中已登记的合约）。")
          .arg(group_name),
      this);
  intro->setObjectName("mutedNote");
  intro->setWordWrap(true);
  lay->addWidget(intro);

  // 第一行：搜索 + 重置
  auto* search_row = new QHBoxLayout();
  search_row->setSpacing(8);
  search_ = new QLineEdit(this);
  search_->setObjectName("inputField");
  search_->setPlaceholderText("搜索名称或代码，如 茅台 / 600519 / 银行");
  search_->setClearButtonEnabled(true);
  search_->setMinimumHeight(30);
  search_row->addWidget(search_, 1);
  auto* reset_btn = new QPushButton("重置筛选", this);
  reset_btn->setObjectName("ghostButton");
  reset_btn->setMinimumHeight(30);
  search_row->addWidget(reset_btn);
  lay->addLayout(search_row);

  // 第二行：多维筛选
  auto* filter_row = new QHBoxLayout();
  filter_row->setSpacing(6);
  auto add_filter = [&](const QString& label, QComboBox*& combo) {
    auto* lab = new QLabel(label, this);
    lab->setObjectName("mutedNote");
    combo = new QComboBox(this);
    combo->setMinimumHeight(30);
    filter_row->addWidget(lab);
    filter_row->addWidget(combo, 1);
  };
  add_filter("主题", theme_);
  add_filter("行业", industry_);
  add_filter("市值", cap_);
  add_filter("板块", board_);
  lay->addLayout(filter_row);

  theme_->addItem("全部主题", "all");
  for (const QString& t : {QStringLiteral("科技"), QStringLiteral("金融"), QStringLiteral("消费"),
                           QStringLiteral("医药"), QStringLiteral("新能源"), QStringLiteral("周期"),
                           QStringLiteral("公用事业与交通")}) {
    theme_->addItem(t, t);
  }

  industry_->addItem("全部行业", "all");
  {
    QStringList industries;
    for (const auto& inst : items_) {
      if (!inst.industry.empty()) {
        const QString ind = QString::fromStdString(inst.industry);
        if (!industries.contains(ind)) industries.push_back(ind);
      }
    }
    industries.sort(Qt::CaseSensitive);
    for (const QString& ind : industries) {
      industry_->addItem(ind, ind);
    }
  }

  cap_->addItem("全部市值", static_cast<int>(CapTier::all));
  cap_->addItem("超大盘 ≥5000亿", static_cast<int>(CapTier::mega));
  cap_->addItem("大盘 1000–5000亿", static_cast<int>(CapTier::large));
  cap_->addItem("中盘 300–1000亿", static_cast<int>(CapTier::mid));
  cap_->addItem("小盘 <300亿", static_cast<int>(CapTier::small));

  board_->addItem("全部板块", "all");
  for (const QString& b : {QStringLiteral("沪市主板"), QStringLiteral("深市主板"),
                           QStringLiteral("科创板"), QStringLiteral("创业板"),
                           QStringLiteral("北交所"), QStringLiteral("指数")}) {
    board_->addItem(b, b);
  }

  table_ = new QTableWidget(this);
  table_->setColumnCount(7);
  table_->setHorizontalHeaderLabels({"选择", "代码", "名称", "行业", "市值", "板块", "状态"});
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
  table_->horizontalHeader()->setSectionResizeMode(6, QHeaderView::Fixed);
  table_->setColumnWidth(0, 52);
  table_->setColumnWidth(1, 92);
  table_->setColumnWidth(3, 92);
  table_->setColumnWidth(4, 92);
  table_->setColumnWidth(5, 86);
  table_->setColumnWidth(6, 108);
  table_->horizontalHeader()->setSectionsClickable(true);
  table_->horizontalHeader()->setSortIndicatorShown(false);
  connect(table_->horizontalHeader(), &QHeaderView::sectionClicked, this,
          [this](int column) { sort_by_column(column); });
  lay->addWidget(table_, 1);

  empty_label_ = new QLabel("没有符合条件的合约，放宽筛选条件或点「重置筛选」再试。", this);
  empty_label_->setObjectName("mutedNote");
  empty_label_->setAlignment(Qt::AlignCenter);
  empty_label_->hide();
  lay->addWidget(empty_label_);

  rebuild_rows();

  auto* footer = new QHBoxLayout();
  count_label_ = new QLabel("符合筛选 0 只 · 已选 0 只", this);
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
  connect(reset_btn, &QPushButton::clicked, this, [this] { reset_filters(); });
  connect(confirm_button_, &QPushButton::clicked, this, &QDialog::accept);
  connect(search_, &QLineEdit::textChanged, this, [this](const QString&) { apply_filter(); });
  for (QComboBox* combo : {theme_, industry_, cap_, board_}) {
    connect(combo, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
            [this](int) { apply_filter(); });
  }
  connect(table_, &QTableWidget::itemChanged, this, [this](QTableWidgetItem* item) {
    if (item == nullptr || item->column() != 0) return;
    const auto* code_item = table_->item(item->row(), 1);
    if (code_item == nullptr) return;
    const QString code = code_item->text();
    if (item->checkState() == Qt::Checked) {
      checked_codes_.insert(code);
    } else {
      checked_codes_.remove(code);
    }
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

  // 开发自检：QFT_PICKER_SORT=<列>:<asc|desc> 打开时按指定列排序，配合 --screenshot 验证。
  if (const QString spec = qEnvironmentVariable("QFT_PICKER_SORT"); !spec.isEmpty()) {
    const QStringList parts = spec.split(':');
    const int col = parts.value(0).toInt();
    if (col > 0 && col < table_->columnCount()) {
      sort_by_column(col);
      if (parts.value(1) == QStringLiteral("desc")) sort_by_column(col);
    }
  }

  apply_filter();
  update_selection_state();
  table_->scrollToTop();
  search_->setFocus();
}

void InstrumentPickerDialog::rebuild_rows() {
  const QSignalBlocker blocker(table_);
  table_->clearContents();
  table_->setRowCount(static_cast<int>(items_.size()));
  for (int r = 0; r < static_cast<int>(items_.size()); ++r) {
    const auto& inst = items_[static_cast<std::size_t>(r)];
    const QString code = QString::fromStdString(inst.code);
    const bool in_group = existing_.contains(code);
    const bool is_index = inst.product == "index";

    auto* check = new QTableWidgetItem();
    if (in_group) {
      // 已在当前分组：只读展示，不重复添加。
      check->setFlags(Qt::ItemIsEnabled);
      check->setCheckState(Qt::Unchecked);
    } else {
      check->setFlags(Qt::ItemIsEnabled | Qt::ItemIsUserCheckable);
      check->setCheckState(checked_codes_.contains(code) ? Qt::Checked : Qt::Unchecked);
    }
    table_->setItem(r, 0, check);
    table_->setItem(r, 1, new QTableWidgetItem(code));
    table_->setItem(r, 2, new QTableWidgetItem(QString::fromStdString(inst.name)));
    auto* ind_item = new QTableWidgetItem(
        is_index || inst.industry.empty() ? QStringLiteral("—")
                                          : QString::fromStdString(inst.industry));
    ind_item->setToolTip(QString("主题：%1").arg(
        theme_of(inst.industry).isEmpty() ? QStringLiteral("—") : theme_of(inst.industry)));
    table_->setItem(r, 3, ind_item);

    auto* cap_item = new QTableWidgetItem(cap_text(inst.market_cap_yi));
    cap_item->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
    table_->setItem(r, 4, cap_item);

    auto* board_item = new QTableWidgetItem(board_of(inst));
    board_item->setToolTip(kind_label(inst.product));
    table_->setItem(r, 5, board_item);

    table_->setItem(r, 6, new QTableWidgetItem(in_group ? QStringLiteral("已在当前分组") : QString()));
    if (in_group) {
      for (int c = 0; c < 7; ++c) {
        if (auto* item = table_->item(r, c)) item->setForeground(QColor(0x8b, 0x94, 0xa6));
      }
    }
  }
  if (sort_column_ >= 0) {
    auto* header = table_->horizontalHeader();
    header->setSortIndicatorShown(true);
    header->setSortIndicator(sort_column_, sort_order_);
  }
}

void InstrumentPickerDialog::sort_by_column(int column) {
  // 「选择」列不参与排序，点击时保持当前排序状态不变。
  if (column <= 0) return;
  if (column == sort_column_) {
    sort_order_ =
        sort_order_ == Qt::AscendingOrder ? Qt::DescendingOrder : Qt::AscendingOrder;
  } else {
    sort_column_ = column;
    sort_order_ = Qt::AscendingOrder;
  }
  const bool asc = sort_order_ == Qt::AscendingOrder;

  auto board_rank = [](const qft::market::Instrument& inst) {
    static const QStringList order{QStringLiteral("沪市主板"), QStringLiteral("深市主板"),
                                   QStringLiteral("科创板"), QStringLiteral("创业板"),
                                   QStringLiteral("北交所"), QStringLiteral("指数")};
    const int idx = order.indexOf(board_of(inst));
    return idx < 0 ? static_cast<int>(order.size()) : idx;
  };
  auto code_of = [](const qft::market::Instrument& inst) {
    return QString::fromStdString(inst.code);
  };
  // 按 6 位数字代码排序，同码再按带市场前缀的完整代码（兼容非 6 位代码）。
  auto numeric_code_of = [&](const qft::market::Instrument& inst) {
    const QString code = code_of(inst);
    return code.size() > 2 ? code.mid(2) : code;
  };

  std::stable_sort(items_.begin(), items_.end(),
                   [&](const qft::market::Instrument& a, const qft::market::Instrument& b) {
                     bool less = false;
                     bool equal = false;
                     switch (column) {
                       case 1: {
                         const int c = numeric_code_of(a).compare(numeric_code_of(b));
                         less = c < 0;
                         equal = c == 0;
                         break;
                       }
                       case 2: {
                         const int c = QString::localeAwareCompare(
                             QString::fromStdString(a.name),
                             QString::fromStdString(b.name));
                         less = c < 0;
                         equal = c == 0;
                         break;
                       }
                       case 3: {
                         const QString x = QString::fromStdString(a.industry);
                         const QString y = QString::fromStdString(b.industry);
                         if (x.isEmpty() != y.isEmpty()) {
                           // 无行业（指数）无论升降序都排在有行业的后面。
                           return !x.isEmpty();
                         }
                         const int c = QString::localeAwareCompare(x, y);
                         less = c < 0;
                         equal = c == 0;
                         break;
                       }
                       case 4: {
                         const double x = a.market_cap_yi;
                         const double y = b.market_cap_yi;
                         if ((x <= 0.0) != (y <= 0.0)) {
                           // 无市值（指数）无论升降序都排在有市值的后面。
                           return x > 0.0;
                         }
                         less = x < y;
                         equal = x == y;
                         break;
                       }
                       case 5: {
                         const int x = board_rank(a);
                         const int y = board_rank(b);
                         less = x < y;
                         equal = x == y;
                         break;
                       }
                       case 6: {
                         const bool x = existing_.contains(code_of(a));
                         const bool y = existing_.contains(code_of(b));
                         less = x < y;  // 未添加的在前
                         equal = x == y;
                         break;
                       }
                       default:
                         return false;
                     }
                     if (equal) {
                       // 同值按代码升序，保证排序结果确定。
                       return code_of(a) < code_of(b);
                     }
                     return asc ? less : !less;
                   });

  rebuild_rows();
  apply_filter();
}

void InstrumentPickerDialog::reset_filters() {
  const QSignalBlocker b1(search_);
  const QSignalBlocker b2(theme_);
  const QSignalBlocker b3(industry_);
  const QSignalBlocker b4(cap_);
  const QSignalBlocker b5(board_);
  search_->clear();
  theme_->setCurrentIndex(0);
  industry_->setCurrentIndex(0);
  cap_->setCurrentIndex(0);
  board_->setCurrentIndex(0);
  apply_filter();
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
  const QString theme = theme_ ? theme_->currentData().toString() : QStringLiteral("all");
  const QString industry = industry_ ? industry_->currentData().toString() : QStringLiteral("all");
  const CapTier tier = cap_ ? static_cast<CapTier>(cap_->currentData().toInt()) : CapTier::all;
  const QString board = board_ ? board_->currentData().toString() : QStringLiteral("all");

  int visible = 0;
  for (int r = 0; r < table_->rowCount(); ++r) {
    const auto& inst = items_[static_cast<std::size_t>(r)];
    const QString code = QString::fromStdString(inst.code);
    const QString name = QString::fromStdString(inst.name);
    const QString ind = QString::fromStdString(inst.industry);
    bool match = true;
    if (theme != "all" && theme_of(inst.industry) != theme) match = false;
    if (match && industry != "all" && ind != industry) match = false;
    if (match && board != "all" && board_of(inst) != board) match = false;
    if (match && tier != CapTier::all) {
      // 指数无市值，不参与市值档位筛选。
      match = inst.product != "index" && tier_of(inst.market_cap_yi) == tier;
    }
    if (match && !needle.isEmpty()) {
      match = code.contains(needle, Qt::CaseInsensitive) || name.contains(needle, Qt::CaseInsensitive) ||
              ind.contains(needle, Qt::CaseInsensitive);
    }
    table_->setRowHidden(r, !match);
    if (match) ++visible;
  }
  matching_ = visible;
  if (empty_label_) empty_label_->setVisible(visible == 0);
  if (visible > 0) table_->scrollToTop();
  update_selection_state();
}

void InstrumentPickerDialog::update_selection_state() {
  int checked = 0;
  for (int r = 0; r < table_->rowCount(); ++r) {
    auto* item = table_->item(r, 0);
    if (item == nullptr) continue;
    if ((item->flags() & Qt::ItemIsUserCheckable) && item->checkState() == Qt::Checked) ++checked;
  }
  if (count_label_) {
    count_label_->setText(QString("符合筛选 %1 只 · 已选 %2 只").arg(matching_).arg(checked));
  }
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
