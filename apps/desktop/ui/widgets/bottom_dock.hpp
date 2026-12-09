#pragma once

#include <QWidget>

#include "ui/theme/theme.hpp"

class QLabel;
class QPlainTextEdit;
class QTabBar;
class QStackedWidget;

namespace qft::ui {

// 底部工作区：委托 / 成交 / 持仓 / 日志。前三个页面在当前版本没有数据源
// （桌面端未接入交易通道），显示明确的空态而不是空表格。
class BottomDock : public QWidget {
    Q_OBJECT

public:
    explicit BottomDock(const ThemeTokens& tokens, QWidget* parent = nullptr);

    void appendLog(const QString& line);
    void clearLog();
    void setActiveTab(int index);
    [[nodiscard]] int activeTab() const;

private:
    QTabBar* tabs_ = nullptr;
    QStackedWidget* pages_ = nullptr;
    QPlainTextEdit* log_ = nullptr;
};

}  // namespace qft::ui
