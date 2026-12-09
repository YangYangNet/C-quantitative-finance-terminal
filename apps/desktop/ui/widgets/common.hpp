#pragma once

#include <QColor>
#include <QLabel>
#include <QPushButton>
#include <QString>
#include <QWidget>

#include "ui/icons.hpp"
#include "ui/theme/theme.hpp"

namespace qft::ui {

// 面板通用件。所有控件都只设置 role / objectName / 动态属性，颜色交给 QSS，
// 业务代码不写内联样式（docs/subsystems/ui.md §9.3）。

QLabel* makeLabel(const QString& text, const char* role = nullptr, QWidget* parent = nullptr);

QLabel* makeIconLabel(const QString& icon_name, const QColor& tint, int px, QWidget* parent);

// 1px 分隔线：QFrame 的 HLine 在深色主题下会带边框/阴影，用空 widget 更可控。
QWidget* makeDivider(QWidget* parent);

// 工具栏 chip：checked 状态由 active 动态属性驱动，改完必须 repolish。
QPushButton* makeChip(const QString& text, QWidget* parent);

// 改动态属性后要重新 polish，否则 QSS 不会重算。
void repolish(QWidget* widget);

// 按数值取涨跌色（红涨绿跌；0 用次级文字色）。
QColor priceColor(const ThemeTokens& t, double value);

// 千分位 + 固定小数位，图表与面板统一口径。
QString formatNumber(double value, int decimals = 2);

}  // namespace qft::ui
