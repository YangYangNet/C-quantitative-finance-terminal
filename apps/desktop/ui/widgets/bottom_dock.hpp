#pragma once

#include <QWidget>

#include "ui/theme/theme.hpp"

class QLabel;
class QPlainTextEdit;

namespace qft::ui {

// 底部工作区：运行日志。决策日志与虚拟账本表在 P4 主线界面中接入。
// 这里只呈现进程自身产生的消息，不合成任何成交或持仓数据。
class BottomDock : public QWidget {
    Q_OBJECT

public:
    explicit BottomDock(const ThemeTokens& tokens, QWidget* parent = nullptr);

    void appendLog(const QString& line);
    void clearLog();

private:
    QLabel* title_ = nullptr;
    QPlainTextEdit* log_view_ = nullptr;
};

}  // namespace qft::ui
