#include "ui/widgets/watchlist_panel.hpp"

#include <QAbstractTableModel>
#include <QFont>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QMouseEvent>
#include <QTableView>
#include <QTabBar>
#include <QToolButton>
#include <QVBoxLayout>

#include <utility>
#include <vector>

#include "ui/icons.hpp"
#include "ui/widgets/common.hpp"

namespace qft::ui {

class WatchlistModel final : public QAbstractTableModel {
public:
    using Row = WatchlistPanel::Row;
    enum Column { Symbol = 0, Name, Last, Change, ColumnCount };

    explicit WatchlistModel(QObject* parent = nullptr)
        : QAbstractTableModel(parent)
    {
    }

    int rowCount(const QModelIndex& parent = QModelIndex()) const override
    {
        return parent.isValid() ? 0 : static_cast<int>(visible_.size());
    }

    int columnCount(const QModelIndex& parent = QModelIndex()) const override
    {
        return parent.isValid() ? 0 : ColumnCount;
    }

    QVariant data(const QModelIndex& index, int role) const override
    {
        if (!index.isValid() || index.row() < 0) {
            return {};
        }
        const int row = static_cast<int>(visible_[static_cast<size_t>(index.row())]);
        const Row& item = rows_[static_cast<size_t>(row)];
        const auto column = static_cast<Column>(index.column());

        if (role == Qt::DisplayRole) {
            switch (column) {
            case Symbol:
                return item.symbol;
            case Name:
                return item.name;
            case Last:
                return item.has_quote ? formatNumber(item.last, item.last >= 1000.0 ? 1 : 2) : QStringLiteral("--");
            case Change:
                return item.has_quote ? QStringLiteral("%1%2%").arg(item.change_pct > 0.0 ? "+" : "")
                                            .arg(formatNumber(item.change_pct, 2))
                                      : QStringLiteral("--");
            case ColumnCount:
                break;
            }
            return {};
        }
        if (role == Qt::ForegroundRole) {
            if (column == Change) {
                return item.has_quote ? priceColor(t_, item.change_pct) : t_.muted;
            }
            if (column == Last) {
                return item.has_quote ? t_.text : t_.muted;
            }
            if (column == Name) {
                return t_.text2;
            }
            return t_.text;
        }
        if (role == Qt::TextAlignmentRole) {
            if (column == Last || column == Change) {
                return static_cast<int>(Qt::AlignRight | Qt::AlignVCenter);
            }
            return static_cast<int>(Qt::AlignLeft | Qt::AlignVCenter);
        }
        if (role == Qt::FontRole && (column == Last || column == Change || column == Symbol)) {
            QFont font(QStringLiteral("Cascadia Mono"));
            font.setStyleHint(QFont::Monospace);
            font.setPixelSize(11);
            return font;
        }
        return {};
    }

    QVariant headerData(int section, Qt::Orientation orientation, int role) const override
    {
        if (orientation != Qt::Horizontal || role != Qt::DisplayRole) {
            return {};
        }
        switch (static_cast<Column>(section)) {
        case Symbol:
            return QStringLiteral("代码");
        case Name:
            return QStringLiteral("名称");
        case Last:
            return QStringLiteral("最新");
        case Change:
            return QStringLiteral("涨跌%");
        case ColumnCount:
            break;
        }
        return {};
    }

    void setRows(QVector<Row> rows)
    {
        beginResetModel();
        rows_ = std::move(rows);
        rebuild_visible();
        endResetModel();
    }

    void setTheme(const ThemeTokens& tokens) { t_ = tokens; }

    void setGroup(const QString& group)
    {
        beginResetModel();
        group_ = group;
        rebuild_visible();
        endResetModel();
    }

    void setFilter(const QString& text)
    {
        beginResetModel();
        filter_ = text.trimmed();
        rebuild_visible();
        endResetModel();
    }

    void updateQuote(const QString& symbol, double last, double change_pct)
    {
        for (size_t i = 0; i < static_cast<size_t>(rows_.size()); ++i) {
            if (rows_[i].symbol != symbol) {
                continue;
            }
            rows_[i].last = last;
            rows_[i].change_pct = change_pct;
            rows_[i].has_quote = true;
            for (size_t v = 0; v < visible_.size(); ++v) {
                if (visible_[v] == i) {
                    const QModelIndex left = index(static_cast<int>(v), Last);
                    const QModelIndex right = index(static_cast<int>(v), Change);
                    emit dataChanged(left, right);
                    break;
                }
            }
            return;
        }
    }

    int rowForSymbol(const QString& symbol) const
    {
        for (size_t v = 0; v < visible_.size(); ++v) {
            if (rows_[visible_[v]].symbol == symbol) {
                return static_cast<int>(v);
            }
        }
        return -1;
    }

    QString symbolAt(int row) const
    {
        if (row < 0 || static_cast<size_t>(row) >= visible_.size()) {
            return {};
        }
        return rows_[visible_[static_cast<size_t>(row)]].symbol;
    }

    QStringList exchanges() const
    {
        QStringList list;
        for (const Row& row : rows_) {
            if (!row.exchange.isEmpty() && !list.contains(row.exchange)) {
                list.append(row.exchange);
            }
        }
        return list;
    }

private:
    void rebuild_visible()
    {
        visible_.clear();
        visible_.reserve(rows_.size());
        for (size_t i = 0; i < static_cast<size_t>(rows_.size()); ++i) {
            const Row& row = rows_[i];
            if (!group_.isEmpty() && row.exchange != group_) {
                continue;
            }
            if (!filter_.isEmpty()
                && !row.symbol.contains(filter_, Qt::CaseInsensitive)
                && !row.name.contains(filter_, Qt::CaseInsensitive)) {
                continue;
            }
            visible_.push_back(i);
        }
    }

    QVector<Row> rows_;
    std::vector<size_t> visible_;
    QString group_;
    QString filter_;
    ThemeTokens t_ = darkTheme();
};

WatchlistPanel::WatchlistPanel(const ThemeTokens& tokens, QWidget* parent)
    : QWidget(parent)
{
    setObjectName("watchPanel");
    setAttribute(Qt::WA_StyledBackground, true);
    setMinimumWidth(232);
    setMaximumWidth(420);

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    auto* header = new QWidget(this);
    header->setObjectName("panelHeader");
    header->setFixedHeight(30);
    auto* header_layout = new QHBoxLayout(header);
    header_layout->setContentsMargins(10, 0, 8, 0);
    header_layout->setSpacing(6);
    header_layout->addWidget(makeLabel(QStringLiteral("自选"), "section", header));
    count_ = makeLabel(QStringLiteral("0"), "hint", header);
    header_layout->addWidget(count_);
    header_layout->addStretch(1);
    auto* add = new QToolButton(header);
    add->setProperty("flat", true);
    add->setIcon(icon(QStringLiteral("expand"), tokens.muted, 14));
    add->setIconSize(QSize(14, 14));
    add->setFixedSize(20, 20);
    add->setEnabled(false);
    add->setToolTip(QStringLiteral("导入合约元数据后可添加（M2 后续）"));
    header_layout->addWidget(add);
    layout->addWidget(header);

    groups_ = new QTabBar(this);
    groups_->setObjectName("watchGroups");
    groups_->setExpanding(false);
    groups_->setDrawBase(false);
    groups_->setFocusPolicy(Qt::NoFocus);
    groups_->addTab(QStringLiteral("全部"));
    groups_->setFixedHeight(30);
    layout->addWidget(groups_);

    model_ = new WatchlistModel(this);
    model_->setTheme(tokens);

    table_ = new QTableView(this);
    table_->setObjectName("watchTable");
    table_->setModel(model_);
    table_->setSelectionBehavior(QAbstractItemView::SelectRows);
    table_->setSelectionMode(QAbstractItemView::SingleSelection);
    table_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table_->setShowGrid(false);
    table_->setWordWrap(false);
    table_->setFrameShape(QFrame::NoFrame);
    table_->verticalHeader()->setVisible(false);
    table_->verticalHeader()->setDefaultSectionSize(28);
    table_->horizontalHeader()->setFixedHeight(24);
    table_->horizontalHeader()->setHighlightSections(false);
    table_->horizontalHeader()->setSectionsClickable(false);
    table_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    table_->setColumnWidth(WatchlistModel::Symbol, 80);
    table_->horizontalHeader()->setSectionResizeMode(WatchlistModel::Symbol, QHeaderView::Fixed);
    table_->horizontalHeader()->setSectionResizeMode(WatchlistModel::Name, QHeaderView::Stretch);
    table_->setColumnWidth(WatchlistModel::Last, 68);
    table_->horizontalHeader()->setSectionResizeMode(WatchlistModel::Last, QHeaderView::Fixed);
    table_->setColumnWidth(WatchlistModel::Change, 58);
    table_->horizontalHeader()->setSectionResizeMode(WatchlistModel::Change, QHeaderView::Fixed);
    layout->addWidget(table_, 1);

    connect(table_, &QTableView::clicked, this, &WatchlistPanel::on_row_activated);
    connect(groups_, &QTabBar::currentChanged, this, [this](int index) {
        model_->setGroup(index <= 0 ? QString() : groups_->tabText(index));
    });
}

void WatchlistPanel::setRows(const QVector<Row>& rows)
{
    rows_ = rows;
    model_->setRows(rows);
    count_->setText(QString::number(static_cast<int>(rows.size())));
    rebuild_groups();
}

void WatchlistPanel::updateQuote(const QString& symbol, double last, double change_pct)
{
    model_->updateQuote(symbol, last, change_pct);
}

void WatchlistPanel::setCurrentSymbol(const QString& symbol)
{
    current_ = symbol;
    const int row = model_->rowForSymbol(symbol);
    if (row >= 0) {
        table_->selectRow(row);
        table_->scrollTo(model_->index(row, 0), QAbstractItemView::PositionAtCenter);
    }
}

QString WatchlistPanel::currentSymbol() const
{
    return current_;
}

void WatchlistPanel::setFilter(const QString& text)
{
    model_->setFilter(text);
}

void WatchlistPanel::rebuild_groups()
{
    while (groups_->count() > 1) {
        groups_->removeTab(groups_->count() - 1);
    }
    const QStringList exchanges = model_->exchanges();
    for (const QString& exchange : exchanges) {
        groups_->addTab(exchange);
    }
    groups_->setVisible(groups_->count() > 2);
}

void WatchlistPanel::on_row_activated(const QModelIndex& index)
{
    const QString symbol = model_->symbolAt(index.row());
    if (symbol.isEmpty()) {
        return;
    }
    current_ = symbol;
    emit symbolActivated(symbol);
}

}  // namespace qft::ui
