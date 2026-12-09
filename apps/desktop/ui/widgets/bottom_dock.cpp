#include "ui/widgets/bottom_dock.hpp"

#include <QHBoxLayout>
#include <QLabel>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QStackedWidget>
#include <QTabBar>
#include <QVBoxLayout>

#include "ui/widgets/common.hpp"

namespace qft::ui {
namespace {

QWidget* make_empty_page(const QString& text, QWidget* parent)
{
    auto* page = new QWidget(parent);
    auto* layout = new QVBoxLayout(page);
    layout->setContentsMargins(12, 12, 12, 12);
    auto* label = makeLabel(text, "muted", page);
    label->setAlignment(Qt::AlignCenter);
    layout->addWidget(label, 1);
    return page;
}

}  // namespace

BottomDock::BottomDock(const ThemeTokens& tokens, QWidget* parent)
    : QWidget(parent)
{
    Q_UNUSED(tokens);
    setObjectName("dock");
    setAttribute(Qt::WA_StyledBackground, true);

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    auto* header = new QWidget(this);
    header->setObjectName("panelHeader");
    header->setFixedHeight(30);
    auto* header_layout = new QHBoxLayout(header);
    header_layout->setContentsMargins(12, 0, 12, 0);
    header_layout->setSpacing(6);

    tabs_ = new QTabBar(header);
    tabs_->setObjectName("dockTabs");
    tabs_->setExpanding(false);
    tabs_->setDrawBase(false);
    tabs_->addTab(QStringLiteral("委托"));
    tabs_->addTab(QStringLiteral("成交"));
    tabs_->addTab(QStringLiteral("持仓"));
    tabs_->addTab(QStringLiteral("日志"));
    header_layout->addWidget(tabs_);
    header_layout->addStretch(1);
    auto* filter = makeChip(QStringLiteral("筛选"), header);
    filter->setEnabled(false);
    filter->setToolTip(QStringLiteral("接入交易通道后可用"));
    header_layout->addWidget(filter);
    layout->addWidget(header);

    pages_ = new QStackedWidget(this);
    pages_->addWidget(make_empty_page(QStringLiteral("暂无委托 · 桌面端未接入交易通道（M6）"), pages_));
    pages_->addWidget(make_empty_page(QStringLiteral("暂无成交 · 桌面端未接入交易通道（M6）"), pages_));
    pages_->addWidget(make_empty_page(QStringLiteral("暂无持仓 · 桌面端未接入交易通道（M6）"), pages_));

    log_ = new QPlainTextEdit(pages_);
    log_->setObjectName("log");
    log_->setReadOnly(true);
    log_->setMaximumBlockCount(2000);
    log_->setPlaceholderText(QStringLiteral("加载与行情事件会记录在这里"));
    pages_->addWidget(log_);
    layout->addWidget(pages_, 1);

    connect(tabs_, &QTabBar::currentChanged, pages_, &QStackedWidget::setCurrentIndex);
    tabs_->setCurrentIndex(0);
    pages_->setCurrentIndex(0);
}

void BottomDock::appendLog(const QString& line)
{
    log_->appendPlainText(line);
}

void BottomDock::clearLog()
{
    log_->clear();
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
