#include "ui/widgets/bottom_dock.hpp"

#include <QHBoxLayout>
#include <QLabel>
#include <QPlainTextEdit>
#include <QVBoxLayout>

#include "ui/widgets/common.hpp"

namespace qft::ui {

BottomDock::BottomDock(const ThemeTokens& tokens, QWidget* parent)
    : QWidget(parent)
{
    Q_UNUSED(tokens);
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
    title_ = makeLabel(QStringLiteral("日志"), "section", header);
    header_layout->addWidget(title_);
    header_layout->addStretch(1);
    layout->addWidget(header);

    log_view_ = new QPlainTextEdit(this);
    log_view_->setObjectName(QStringLiteral("auditTable"));
    log_view_->setReadOnly(true);
    log_view_->setMaximumBlockCount(1000);
    log_view_->setPlaceholderText(QStringLiteral("暂无日志"));
    layout->addWidget(log_view_, 1);
}

void BottomDock::appendLog(const QString& line)
{
    log_view_->appendPlainText(line);
}

void BottomDock::clearLog()
{
    log_view_->clear();
}

}  // namespace qft::ui
