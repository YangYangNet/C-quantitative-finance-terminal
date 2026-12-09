#include "ui/widgets/trade_panel.hpp"

#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QVBoxLayout>

#include "ui/widgets/common.hpp"

namespace qft::ui {
namespace {

QLabel* make_tag(const QString& text, QWidget* parent)
{
    auto* tag = new QLabel(text, parent);
    tag->setObjectName("tag");
    tag->setAlignment(Qt::AlignCenter);
    return tag;
}

void add_kv(QGridLayout* grid, int row, const QString& key, QLabel* value)
{
    auto* key_label = makeLabel(key, "muted", grid->parentWidget());
    grid->addWidget(key_label, row, 0, Qt::AlignLeft | Qt::AlignVCenter);
    grid->addWidget(value, row, 1, Qt::AlignRight | Qt::AlignVCenter);
}

}  // namespace

TradePanel::TradePanel(const ThemeTokens& tokens, QWidget* parent)
    : QWidget(parent)
{
    Q_UNUSED(tokens);
    setObjectName("panel");
    setAttribute(Qt::WA_StyledBackground, true);
    setMinimumWidth(260);
    setMaximumWidth(400);

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(12, 10, 12, 10);
    layout->setSpacing(8);

    auto* header = new QHBoxLayout();
    header->addWidget(makeLabel(QStringLiteral("下单"), "section", this));
    header->addStretch(1);
    header->addWidget(make_tag(QStringLiteral("未接入"), this));
    layout->addLayout(header);

    auto* contract = new QHBoxLayout();
    contract->setSpacing(6);
    symbol_ = makeLabel(QStringLiteral("--"), "mono-strong", this);
    name_ = makeLabel(QString(), "muted", this);
    exchange_ = make_tag(QString(), this);
    contract->addWidget(symbol_);
    contract->addWidget(name_);
    contract->addWidget(exchange_);
    contract->addStretch(1);
    price_ = makeLabel(QString(), "mono-strong", this);
    contract->addWidget(price_);
    layout->addLayout(contract);

    auto* direction = new QHBoxLayout();
    direction->setSpacing(4);
    auto* buy = new QPushButton(QStringLiteral("买入"), this);
    buy->setObjectName("buy");
    buy->setProperty("active", true);
    buy->setEnabled(false);
    auto* sell = new QPushButton(QStringLiteral("卖出"), this);
    sell->setObjectName("sell");
    sell->setEnabled(false);
    direction->addWidget(buy, 1);
    direction->addWidget(sell, 1);
    layout->addLayout(direction);

    auto* offset = new QHBoxLayout();
    offset->setSpacing(4);
    for (const QString& text : {QStringLiteral("开仓"), QStringLiteral("平今"), QStringLiteral("平昨")}) {
        auto* button = new QPushButton(text, this);
        button->setProperty("seg", true);
        button->setProperty("active", text == QStringLiteral("开仓"));
        button->setEnabled(false);
        offset->addWidget(button, 1);
    }
    layout->addLayout(offset);

    auto* price_label = makeLabel(QStringLiteral("价格"), "muted", this);
    layout->addWidget(price_label);
    auto* price_edit = new QLineEdit(this);
    price_edit->setEnabled(false);
    price_edit->setPlaceholderText(QStringLiteral("--"));
    layout->addWidget(price_edit);

    auto* qty_label = makeLabel(QStringLiteral("数量"), "muted", this);
    layout->addWidget(qty_label);
    auto* qty_edit = new QLineEdit(this);
    qty_edit->setEnabled(false);
    qty_edit->setPlaceholderText(QStringLiteral("--"));
    layout->addWidget(qty_edit);

    auto* grid = new QGridLayout();
    grid->setContentsMargins(0, 2, 0, 2);
    grid->setVerticalSpacing(4);
    const auto add_row = [this, grid](int row, const QString& key) {
        auto* value = makeLabel(QStringLiteral("--"), "mono", this);
        add_kv(grid, row, key, value);
    };
    add_row(0, QStringLiteral("保证金"));
    add_row(1, QStringLiteral("手续费"));
    add_row(2, QStringLiteral("可用资金"));
    layout->addLayout(grid);

    auto* submit = new QPushButton(QStringLiteral("交易通道未接入"), this);
    submit->setObjectName("primary");
    submit->setProperty("dir", QStringLiteral("buy"));
    submit->setEnabled(false);
    submit->setMinimumHeight(36);
    layout->addWidget(submit);
    layout->addWidget(makeLabel(QStringLiteral("桌面端目前只连行情；交易接入见 ADR-030 与 M6"), "hint", this));

    layout->addWidget(makeDivider(this));

    auto* pos_header = new QHBoxLayout();
    pos_header->addWidget(makeLabel(QStringLiteral("持仓"), "section", this));
    pos_header->addStretch(1);
    auto* pos_tag = make_tag(QStringLiteral("0"), this);
    pos_header->addWidget(pos_tag);
    layout->addLayout(pos_header);
    auto* empty_pos = makeLabel(QStringLiteral("当前无持仓"), "muted", this);
    layout->addWidget(empty_pos);

    layout->addWidget(makeDivider(this));

    auto* data_header = new QHBoxLayout();
    data_header->addWidget(makeLabel(QStringLiteral("数据"), "section", this));
    data_header->addStretch(1);
    layout->addLayout(data_header);

    auto* data_grid = new QGridLayout();
    data_grid->setContentsMargins(0, 2, 0, 2);
    data_grid->setVerticalSpacing(4);
    data_bars_ = makeLabel(QStringLiteral("--"), "mono", this);
    data_source_ = makeLabel(QStringLiteral("--"), "mono", this);
    data_gaps_ = makeLabel(QStringLiteral("--"), "mono", this);
    add_kv(data_grid, 0, QStringLiteral("K 线"), data_bars_);
    add_kv(data_grid, 1, QStringLiteral("来源"), data_source_);
    add_kv(data_grid, 2, QStringLiteral("缺口"), data_gaps_);
    layout->addLayout(data_grid);

    layout->addStretch(1);
}

void TradePanel::setInstrument(const QString& symbol, const QString& name, const QString& exchange)
{
    symbol_->setText(symbol);
    name_->setText(name);
    exchange_->setText(exchange);
    exchange_->setVisible(!exchange.isEmpty());
}

void TradePanel::setLastPrice(double price, double change_pct)
{
    price_->setText(formatNumber(price));
    price_->setProperty("role", change_pct > 0.0 ? "up" : (change_pct < 0.0 ? "down" : "mono-strong"));
    repolish(price_);
}

void TradePanel::setDataInfo(int bars, int visible, const QString& source, qint64 load_ms, int gaps)
{
    data_bars_->setText(QStringLiteral("%1 根 / 可见 %2").arg(bars).arg(visible));
    data_source_->setText(QStringLiteral("%1 · %2 ms").arg(source).arg(load_ms));
    data_gaps_->setText(gaps == 0 ? QStringLiteral("无") : QString::number(gaps));
    data_gaps_->setProperty("role", gaps == 0 ? "mono" : "warn");
    repolish(data_gaps_);
}

}  // namespace qft::ui
