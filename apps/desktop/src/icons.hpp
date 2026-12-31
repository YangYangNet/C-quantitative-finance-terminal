#pragma once

#include <QColor>
#include <QIcon>
#include <QString>

// Lucide 风格线性图标：24×24 viewBox、stroke 1.5、显示 16×16，按 DPR 绘制并缓存。
[[nodiscard]] QIcon make_line_icon(const QString& name, const QColor& color, int size = 16);
