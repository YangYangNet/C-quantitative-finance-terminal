#include "icons.hpp"

#include <QByteArray>
#include <QFile>
#include <QImage>
#include <QPainter>
#include <QPixmapCache>
#include <QSvgRenderer>

namespace qft::ui {
namespace {

// QPixmapCache 键：name|tint|px|dpr。四个维度缺一不可 —— 少 tint 会让不同色
// 图标串色，少 dpr 会让高 DPI 拿到低清图。QPixmapCache 是全局的，键加命名空间
// 前缀避免和其他缓存撞车。
QString cacheKey(const QString& name, const QColor& tint, int px, qreal dpr) {
    return QStringLiteral("qft.ui.icon|%1|%2|%3|%4")
        .arg(name, tint.name(), QString::number(px), QString::number(dpr));
}

QByteArray loadSvg(const QString& name) {
    // 资源前缀与 qt_add_resources 的 PREFIX 一致（文档 §4.6）。
    QFile file(QStringLiteral(":/icons/%1.svg").arg(name));
    if (!file.open(QIODevice::ReadOnly)) {
        return {};
    }
    return file.readAll();
}

}  // namespace

const QStringList& iconNames() {
    static const QStringList names = {
        QStringLiteral("search"),      QStringLiteral("collapse"),
        QStringLiteral("refresh"),     QStringLiteral("cancel"),
        QStringLiteral("settings"),    QStringLiteral("expand"),
        QStringLiteral("float"),       QStringLiteral("close"),
        QStringLiteral("warning"),     QStringLiteral("success"),
        QStringLiteral("failure"),     QStringLiteral("connection"),
    };
    return names;
}

QPixmap renderPixmap(const QString& name, const QColor& tint, int px, qreal dpr) {
    if (!iconNames().contains(name) || px <= 0 || tint.isValid() == false) {
        return {};
    }
    QPixmap cached;
    const QString key = cacheKey(name, tint, px, dpr);
    if (QPixmapCache::find(key, &cached) && !cached.isNull()) {
        return cached;
    }

    QByteArray svg = loadSvg(name);
    if (svg.isEmpty()) {
        return {};
    }
    // QSvgRenderer 不解析 currentColor，直接加载一律画黑。渲染前把字符串替换
    // 成实际色值；图标是单色线性描边，这样就能继承主题文字色。
    svg.replace("currentColor", tint.name().toUtf8());
    // 24 viewBox 的 1.5 描边缩到 12–16px 后有效线宽只有 0.75–1.0px，看着虚；
    // 小尺寸加粗到 1.75，大尺寸保持设计令牌原值。
    if (px <= 16) {
        svg.replace("stroke-width=\"1.5\"", "stroke-width=\"1.75\"");
    }

    QSvgRenderer renderer(svg);
    if (!renderer.isValid()) {
        return {};
    }
    const int side = qMax(1, qRound(px * dpr));
    QImage image(side, side, QImage::Format_ARGB32_Premultiplied);
    image.fill(Qt::transparent);
    QPainter painter(&image);
    renderer.render(&painter, QRectF(0, 0, side, side));
    painter.end();

    QPixmap pixmap = QPixmap::fromImage(image);
    pixmap.setDevicePixelRatio(dpr);
    QPixmapCache::insert(key, pixmap);
    return pixmap;
}

QIcon icon(const QString& name, const QColor& tint, int px) {
    QIcon result;
    // 三档都塞进 QIcon：Qt 按目标绘制设备的 DPR 自动挑最合适的一张。
    for (const qreal dpr : {1.0, 1.5, 2.0}) {
        const QPixmap pixmap = renderPixmap(name, tint, px, dpr);
        if (!pixmap.isNull()) {
            result.addPixmap(pixmap);
        }
    }
    return result;
}

}  // namespace qft::ui
