#include "ui/widgets/common.hpp"

#include <QFontMetrics>
#include <QLocale>
#include <QPixmap>
#include <QStyle>

namespace qft::ui {

QLabel* makeLabel(const QString& text, const char* role, QWidget* parent)
{
    auto* label = new QLabel(text, parent);
    if (role != nullptr) {
        label->setProperty("role", role);
    }
    return label;
}

QLabel* makeIconLabel(const QString& icon_name, const QColor& tint, int px, QWidget* parent)
{
    auto* label = new QLabel(parent);
    const QPixmap pixmap = renderPixmap(icon_name, tint, px, parent != nullptr ? parent->devicePixelRatioF() : 1.0);
    label->setPixmap(pixmap);
    label->setFixedSize(pixmap.width() / pixmap.devicePixelRatio(), pixmap.height() / pixmap.devicePixelRatio());
    return label;
}

QWidget* makeDivider(QWidget* parent)
{
    auto* line = new QWidget(parent);
    line->setObjectName("divider");
    line->setAttribute(Qt::WA_StyledBackground, true);
    line->setFixedSize(1, 14);
    return line;
}

QPushButton* makeChip(const QString& text, QWidget* parent)
{
    auto* chip = new QPushButton(text, parent);
    chip->setProperty("chip", true);
    chip->setCursor(Qt::PointingHandCursor);
    chip->setFocusPolicy(Qt::NoFocus);
    return chip;
}

void repolish(QWidget* widget)
{
    if (widget == nullptr) {
        return;
    }
    widget->style()->unpolish(widget);
    widget->style()->polish(widget);
    widget->update();
}

QColor priceColor(const ThemeTokens& t, double value)
{
    if (value > 0.0) {
        return t.up;
    }
    if (value < 0.0) {
        return t.down;
    }
    return t.text2;
}

QString formatNumber(double value, int decimals)
{
    return QLocale::c().toString(value, 'f', decimals);
}

}  // namespace qft::ui
