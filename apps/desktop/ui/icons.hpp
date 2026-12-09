#pragma once

#include <QColor>
#include <QIcon>
#include <QPixmap>
#include <QString>
#include <QStringList>

namespace qft::ui {

// 设计文档 §9.9 的 12 个语义名。也是资源白名单：拒绝任意路径，避免资源遍历。
const QStringList& iconNames();

// 取一个图标。tint 会替换 SVG 里的 currentColor；内部按 1x/1.5x/2x 三档
// 各生成一张带 devicePixelRatio 的位图塞进 QIcon，跨屏 DPI 切换不丢清晰度。
QIcon icon(const QString& name, const QColor& tint, int px = 16);

// 底层渲染函数。selftest 用它做像素级断言（QPixmapCache 命中也走同一路径）。
// dpr 必须是 1.0 / 1.5 / 2.0 之一；返回图已 setDevicePixelRatio(dpr)。
QPixmap renderPixmap(const QString& name, const QColor& tint, int px, qreal dpr = 1.0);

}  // namespace qft::ui
