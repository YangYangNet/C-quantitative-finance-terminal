#include "ui/widgets/bottom_dock.hpp"

#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QStackedWidget>
#include <QTabBar>
#include <QTableView>
#include <QVBoxLayout>

#include "ui/widgets/common.hpp"

namespace qft::ui {
namespace {

void configure_table(QTableView* view, AuditTableDelegate* delegate)
{
    view->setObjectName(QStringLiteral("auditTable"));
    view->setItemDelegate(delegate);
    view->setShowGrid(false);
    view->setSelectionBehavior(QAbstractItemView::SelectRows);
    view->setEditTriggers(QAbstractItemView::NoEditTriggers);
    view->setFocusPolicy(Qt::NoFocus);
    view->verticalHeader()->hide();
    view->verticalHeader()->setDefaultSectionSize(28);
    view->horizontalHeader()->setFixedHeight(26);
    view->horizontalHeader()->setSectionResizeMode(QHeaderView::Interactive);
    view->horizontalHeader()->setStretchLastSection(true);
}

}  // namespace

BottomDock::BottomDock(const ThemeTokens& tokens, QWidget* parent)
    : QWidget(parent)
{
    setObjectName(QStringLiteral("dock"));
    setAttribute(Qt::WA_StyledBackground, true);

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    auto* header = new QWidget(this);
    header->setObjectName(QStringLiteral("panelHeader"));
    header->setFixedHeight(30);
    auto* header_layout = new QHBoxLayout(header);
    header_layout->setContentsMargins(12, 0, 12, 0);
    header_layout->setSpacing(6);

    tabs_ = new QTabBar(header);
    tabs_->setObjectName(QStringLiteral("dockTabs"));
    tabs_->setExpanding(false);
    tabs_->setDrawBase(false);
    for (const QString& name : {QStringLiteral("委托"), QStringLiteral("成交"),
                                QStringLiteral("持仓"), QStringLiteral("日志")}) {
        tabs_->addTab(name);
    }
    header_layout->addWidget(tabs_);
    header_layout->addStretch(1);

    filter_chip_ = makeChip(QStringLiteral("筛选"), header);
    filter_chip_->setCheckable(true);
    filter_chip_->setToolTip(QStringLiteral("按合约 / 订单号 / 成交编号过滤当前页"));
    header_layout->addWidget(filter_chip_);
    filter_edit_ = new QLineEdit(header);
    filter_edit_->setObjectName(QStringLiteral("auditFilter"));
    filter_edit_->setPlaceholderText(QStringLiteral("筛选本页…"));
    filter_edit_->setFixedWidth(140);
    filter_edit_->hide();
    header_layout->addWidget(filter_edit_);
    layout->addWidget(header);

    auto* delegate = new AuditTableDelegate(tokens, this);
    pages_ = new QStackedWidget(this);

    orders_model_ = new OrderTableModel(this);
    QWidget* orders_page = make_table_page(
        QStringLiteral("暂无委托 · 审计库未接入或还没有订单"), &orders_view_, &orders_empty_,
        &orders_stack_);
    configure_table(orders_view_, delegate);
    orders_view_->setModel(orders_model_);
    pages_->addWidget(orders_page);

    trades_model_ = new TradeTableModel(this);
    QWidget* trades_page = make_table_page(
        QStringLiteral("暂无成交 · 审计库里还没有 FillEvent"), &trades_view_, &trades_empty_,
        &trades_stack_);
    configure_table(trades_view_, delegate);
    trades_view_->setModel(trades_model_);
    pages_->addWidget(trades_page);

    positions_model_ = new PositionTableModel(this);
    QWidget* positions_page = make_table_page(
        QStringLiteral("暂无持仓 · 柜台持仓在日报落库后显示"), &positions_view_, &positions_empty_,
        &positions_stack_);
    configure_table(positions_view_, delegate);
    positions_view_->setModel(positions_model_);
    pages_->addWidget(positions_page);

    logs_model_ = new LogTableModel(this);
    QWidget* logs_page = make_table_page(QStringLiteral("暂无日志"), &logs_view_, &logs_empty_,
                                         &logs_stack_);
    configure_table(logs_view_, delegate);
    logs_view_->setModel(logs_model_);
    logs_view_->horizontalHeader()->resizeSection(3, 520);
    pages_->addWidget(logs_page);

    layout->addWidget(pages_, 1);

    connect(tabs_, &QTabBar::currentChanged, pages_, &QStackedWidget::setCurrentIndex);
    connect(filter_chip_, &QPushButton::toggled, this, [this](bool on) {
        filter_edit_->setVisible(on);
        filter_chip_->setProperty("active", on);
        repolish(filter_chip_);
        if (!on) filter_edit_->clear();
    });
    connect(filter_edit_, &QLineEdit::textChanged, this, &BottomDock::apply_filter);
    tabs_->setCurrentIndex(0);
    pages_->setCurrentIndex(0);
    refresh_counts();
}

QWidget* BottomDock::make_table_page(const QString& empty_text, QTableView** view_out,
                                     QLabel** empty_out, QStackedWidget** stack_out)
{
    auto* page = new QWidget(pages_);
    auto* layout = new QVBoxLayout(page);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    auto* stack = new QStackedWidget(page);
    auto* empty_widget = new QWidget(stack);
    auto* empty_layout = new QVBoxLayout(empty_widget);
    empty_layout->setContentsMargins(12, 12, 12, 12);
    auto* label = makeLabel(empty_text, "muted", empty_widget);
    label->setAlignment(Qt::AlignCenter);
    label->setWordWrap(true);
    empty_layout->addWidget(label, 1);
    stack->addWidget(empty_widget);

    auto* view = new QTableView(stack);
    stack->addWidget(view);
    layout->addWidget(stack);

    *view_out = view;
    *empty_out = label;
    *stack_out = stack;
    stack->setCurrentIndex(0);
    return page;
}

void BottomDock::appendLog(const QString& line)
{
    const QString prefix = line.startsWith(QStringLiteral("[error]")) ? QStringLiteral("ERROR")
                           : line.startsWith(QStringLiteral("[warn]")) ? QStringLiteral("WARN")
                                                                       : QStringLiteral("INFO");
    logs_model_->appendRuntime(prefix, line);
    refresh_counts();
}

void BottomDock::clearLog()
{
    // 审计事件是账本的一部分，运行期日志可以清空，审计事件不能假装消失。
    logs_model_->clearRuntime();
}

void BottomDock::setAuditSnapshot(const AuditSnapshot& snapshot)
{
    orders_model_->setRows(snapshot.orders);
    trades_model_->setRows(snapshot.trades);
    positions_model_->setRows(snapshot.positions);
    logs_model_->setAuditRows(snapshot.events);
    apply_filter(filter_edit_->text());
    if (snapshot.warning != last_warning_) {
        for (const QString& line : snapshot.warning.split(QLatin1Char('\n'))) {
            if (!line.isEmpty()) logs_model_->appendRuntime(QStringLiteral("AUDIT"), line);
        }
        last_warning_ = snapshot.warning;
    }
    refresh_counts();
}

void BottomDock::apply_filter(const QString& text)
{
    orders_model_->setFilter(text);
    trades_model_->setFilter(text);
    positions_model_->setFilter(text);
    logs_model_->setFilter(text);
    refresh_counts();
}

void BottomDock::refresh_counts()
{
    const auto count_text = [](const QString& name, int count) {
        return count > 0 ? QStringLiteral("%1 %2").arg(name).arg(count) : name;
    };
    tabs_->setTabText(0, count_text(QStringLiteral("委托"), orders_model_->rowCount()));
    tabs_->setTabText(1, count_text(QStringLiteral("成交"), trades_model_->rowCount()));
    tabs_->setTabText(2, count_text(QStringLiteral("持仓"), positions_model_->rowCount()));
    tabs_->setTabText(3, count_text(QStringLiteral("日志"), logs_model_->rowCount()));

    orders_stack_->setCurrentIndex(orders_model_->rowCount() == 0 ? 0 : 1);
    trades_stack_->setCurrentIndex(trades_model_->rowCount() == 0 ? 0 : 1);
    positions_stack_->setCurrentIndex(positions_model_->rowCount() == 0 ? 0 : 1);
    logs_stack_->setCurrentIndex(logs_model_->rowCount() == 0 ? 0 : 1);
}

void BottomDock::setActiveTab(int index)
{
    tabs_->setCurrentIndex(index);
}

int BottomDock::activeTab() const
{
    return tabs_->currentIndex();
}

}  // namespace qft::ui
