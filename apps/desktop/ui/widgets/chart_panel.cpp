#include "ui/widgets/chart_panel.hpp"

#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QVBoxLayout>

#include "candle_widget.hpp"
#include "ui/widgets/common.hpp"

namespace qft::ui {
namespace {

QString ohlc_text(double open, double high, double low, double close)
{
    return QStringLiteral("O %1    H %2    L %3    C %4")
        .arg(formatNumber(open))
        .arg(formatNumber(high))
        .arg(formatNumber(low))
        .arg(formatNumber(close));
}

}  // namespace

ChartPanel::ChartPanel(const ThemeTokens& tokens, QWidget* parent)
    : QWidget(parent), t_(tokens)
{
    setObjectName("chartPanel");
    setAttribute(Qt::WA_StyledBackground, true);

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    auto* header = new QWidget(this);
    header->setObjectName("chartHeader");
    setAttribute(Qt::WA_StyledBackground, true);
    header->setFixedHeight(56);
    auto* header_layout = new QVBoxLayout(header);
    header_layout->setContentsMargins(12, 6, 12, 6);
    header_layout->setSpacing(2);

    auto* title_row = new QHBoxLayout();
    title_row->setSpacing(6);
    symbol_label_ = makeLabel(QStringLiteral("--"), nullptr, header);
    symbol_label_->setObjectName("chartSymbol");
    title_row->addWidget(symbol_label_);
    name_label_ = makeLabel(QString(), "text2", header);
    title_row->addWidget(name_label_);
    exchange_label_ = makeLabel(QString(), nullptr, header);
    exchange_label_->setObjectName("tag");
    title_row->addWidget(exchange_label_);
    title_row->addStretch(1);
    change_label_ = makeLabel(QString(), "mono-strong", header);
    title_row->addWidget(change_label_);
    header_layout->addLayout(title_row);

    auto* value_row = new QHBoxLayout();
    value_row->setSpacing(16);
    ohlc_label_ = makeLabel(QString(), "mono", header);
    value_row->addWidget(ohlc_label_);
    value_row->addStretch(1);
    ma5_label_ = makeLabel(QString(), "mono", header);
    ma10_label_ = makeLabel(QString(), "mono", header);
    ma20_label_ = makeLabel(QString(), "mono", header);
    value_row->addWidget(ma5_label_);
    value_row->addWidget(ma10_label_);
    value_row->addWidget(ma20_label_);
    header_layout->addLayout(value_row);
    layout->addWidget(header);

    auto* toolbar = new QWidget(this);
    toolbar->setObjectName("chartToolbar");
    setAttribute(Qt::WA_StyledBackground, true);
    toolbar->setFixedHeight(34);
    auto* toolbar_layout = new QHBoxLayout(toolbar);
    toolbar_layout->setContentsMargins(12, 0, 12, 0);
    toolbar_layout->setSpacing(4);

    timeframe_row_ = new QWidget(toolbar);
    timeframe_layout_ = new QHBoxLayout(timeframe_row_);
    timeframe_layout_->setContentsMargins(0, 0, 0, 0);
    timeframe_layout_->setSpacing(2);
    toolbar_layout->addWidget(timeframe_row_);
    toolbar_layout->addSpacing(6);
    toolbar_layout->addWidget(makeDivider(toolbar), 0, Qt::AlignVCenter);
    toolbar_layout->addSpacing(6);
    ma_chip_ = makeChip(QStringLiteral("MA"), toolbar);
    ma_chip_->setToolTip(QStringLiteral("均线"));
    connect(ma_chip_, &QPushButton::clicked, this, [this](bool checked) {
        apply_active(ma_chip_, checked);
        emit maToggled(checked);
    });
    toolbar_layout->addWidget(ma_chip_);
    vol_chip_ = makeChip(QStringLiteral("VOL"), toolbar);
    vol_chip_->setToolTip(QStringLiteral("成交量"));
    connect(vol_chip_, &QPushButton::clicked, this, [this](bool checked) {
        apply_active(vol_chip_, checked);
        emit volToggled(checked);
    });
    toolbar_layout->addWidget(vol_chip_);
    toolbar_layout->addStretch(1);
    auto* mode_hint = makeLabel(QStringLiteral("分时"), "hint", toolbar);
    mode_hint->setToolTip(QStringLiteral("分时图在 M5 之后提供"));
    mode_hint->setEnabled(false);
    toolbar_layout->addWidget(mode_hint);
    layout->addWidget(toolbar);

    chart_ = new CandleWidget(tokens, this);
    layout->addWidget(chart_, 1);

    setMaChecked(true);
    setVolChecked(true);
}

void ChartPanel::apply_active(QPushButton* button, bool active)
{
    button->setProperty("active", active);
    repolish(button);
}

void ChartPanel::setInstrument(const QString& symbol, const QString& name, const QString& exchange)
{
    symbol_label_->setText(symbol);
    name_label_->setText(name);
    exchange_label_->setText(exchange);
    exchange_label_->setVisible(!exchange.isEmpty());
}

void ChartPanel::setBar(double open, double high, double low, double close, double prev_close)
{
    ohlc_label_->setText(ohlc_text(open, high, low, close));
    if (prev_close > 0.0) {
        const double diff = close - prev_close;
        const double pct = diff / prev_close * 100.0;
        change_label_->setText(QStringLiteral("%1%2  %3%4%")
                                   .arg(diff >= 0.0 ? "+" : "")
                                   .arg(formatNumber(diff))
                                   .arg(pct >= 0.0 ? "+" : "")
                                   .arg(formatNumber(pct, 2)));
        change_label_->setProperty("role", diff >= 0.0 ? "up" : "down");
    } else {
        change_label_->setText(QString());
        change_label_->setProperty("role", "mono-strong");
    }
    repolish(change_label_);
}

void ChartPanel::setIndicators(double ma5, double ma10, double ma20)
{
    const auto paint = [this](QLabel* label, const QString& name, double value, const QColor& color) {
        label->setText(QStringLiteral("<span style=\"color:%1\">%2 %3</span>")
                           .arg(color.name(), name, formatNumber(value)));
    };
    paint(ma5_label_, QStringLiteral("MA5"), ma5, t_.ma5);
    paint(ma10_label_, QStringLiteral("MA10"), ma10, t_.ma10);
    paint(ma20_label_, QStringLiteral("MA20"), ma20, t_.ma20);
}

void ChartPanel::clearBar()
{
    ohlc_label_->setText(QString());
    change_label_->setText(QString());
    ma5_label_->setText(QString());
    ma10_label_->setText(QString());
    ma20_label_->setText(QString());
}

void ChartPanel::setTimeframes(const QStringList& timeframes, const QString& current)
{
    timeframes_ = timeframes;
    current_timeframe_ = current;
    while (QLayoutItem* item = timeframe_layout_->takeAt(0)) {
        if (QWidget* widget = item->widget()) {
            widget->deleteLater();
        }
        delete item;
    }
    for (const QString& timeframe : timeframes_) {
        auto* chip = makeChip(timeframe, timeframe_row_);
        chip->setProperty("active", timeframe == current_timeframe_);
        chip->setToolTip(QStringLiteral("切换到 %1").arg(timeframe));
        connect(chip, &QPushButton::clicked, this, [this, timeframe]() { emit timeframeActivated(timeframe); });
        timeframe_layout_->addWidget(chip);
    }
}

void ChartPanel::setCurrentTimeframe(const QString& timeframe)
{
    current_timeframe_ = timeframe;
    for (int i = 0; i < timeframe_layout_->count(); ++i) {
        auto* chip = qobject_cast<QPushButton*>(timeframe_layout_->itemAt(i)->widget());
        if (chip == nullptr) {
            continue;
        }
        apply_active(chip, chip->text() == timeframe);
    }
}

void ChartPanel::setMaChecked(bool checked)
{
    apply_active(ma_chip_, checked);
}

void ChartPanel::setVolChecked(bool checked)
{
    apply_active(vol_chip_, checked);
}

}  // namespace qft::ui
