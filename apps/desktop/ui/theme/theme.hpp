#pragma once

#include <QColor>
#include <QString>

class QApplication;

// 视觉令牌的唯一来源：控件不写字面量颜色，QSS 由这里的值生成。
struct ThemeTokens {
    QColor bg;
    QColor canvas;
    QColor chrome;
    QColor panel;
    QColor raised;
    QColor hover;
    QColor border;
    QColor border2;
    QColor handle;  // 滚动条滑块 hover
    QColor grid;
    QColor text;
    QColor text2;
    QColor muted;
    QColor accent;
    QColor onAccent;  // accent 背景上的前景色
    QColor up;
    QColor down;
    QColor upHover;    // 买入/上涨按钮 hover
    QColor downHover;  // 卖出/下跌按钮 hover
    QColor warn;
    QColor danger;
    QColor ma5;
    QColor ma10;
    QColor ma20;
};

ThemeTokens darkTheme();

// 生成全局 QSS。占位符以 @name@ 写在模板里，运行时替换。
QString styleSheet(const ThemeTokens& t);

// Fusion + QPalette + QSS，一次装好。
void applyTheme(QApplication& app, const ThemeTokens& t);
