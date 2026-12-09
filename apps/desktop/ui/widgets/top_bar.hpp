#pragma once

#include <QWidget>

#include "ui/theme/theme.hpp"

class QLabel;
class QLineEdit;

namespace qft::ui {

// 顶栏：logo / 工作区 / 搜索 / 数据源胶囊 / 连接状态 / 工具按钮。
// 只发信号，不直接改业务状态；颜色全部由 theme 的 QSS 提供。
class TopBar : public QWidget {
    Q_OBJECT

public:
    explicit TopBar(const ThemeTokens& tokens, QWidget* parent = nullptr);

    void setSourceText(const QString& text);
    void setConnected(bool connected, const QString& text);
    void setSearchPlaceholder(const QString& text);

signals:
    void searchChanged(const QString& text);
    void refreshRequested();
    void settingsRequested();

private:
    QLabel* source_pill_ = nullptr;
    QLabel* conn_icon_ = nullptr;
    QLabel* conn_text_ = nullptr;
    QLineEdit* search_ = nullptr;
    const ThemeTokens t_;
};

}  // namespace qft::ui
