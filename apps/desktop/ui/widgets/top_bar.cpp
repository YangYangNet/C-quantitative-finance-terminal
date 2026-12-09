#include "ui/widgets/top_bar.hpp"

#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPainter>
#include <QToolButton>

#include "ui/icons.hpp"
#include "ui/widgets/common.hpp"

namespace qft::ui {
namespace {

// 工作区下拉箭头。QSS 覆盖 ::drop-down 后 Fusion 的箭头就没了（原型踩过），
// 所以这里手绘一条 8x8 折线，不依赖字体字形（Segoe UI 没有 ⌄）。
class Chevron final : public QWidget {
public:
    Chevron(const QColor& color, QWidget* parent)
        : QWidget(parent), color_(color)
    {
        setFixedSize(8, 8);
    }

protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing, true);
        QPen pen(color_, 1.2);
        pen.setCapStyle(Qt::RoundCap);
        pen.setJoinStyle(Qt::RoundJoin);
        painter.setPen(pen);
        painter.drawLine(QPointF(1.0, 3.0), QPointF(4.0, 6.0));
        painter.drawLine(QPointF(4.0, 6.0), QPointF(7.0, 3.0));
    }

private:
    QColor color_;
};

QToolButton* makeToolButton(const QString& icon_name, const QColor& tint, const QString& tip, QWidget* parent)
{
    auto* button = new QToolButton(parent);
    button->setProperty("flat", true);
    button->setIcon(icon(icon_name, tint, 16));
    button->setIconSize(QSize(16, 16));
    button->setFixedSize(24, 24);
    button->setCursor(Qt::PointingHandCursor);
    button->setToolTip(tip);
    return button;
}

}  // namespace

TopBar::TopBar(const ThemeTokens& tokens, QWidget* parent)
    : QWidget(parent), t_(tokens)
{
    setObjectName("topBar");
    setAttribute(Qt::WA_StyledBackground, true);
    setFixedHeight(44);

    auto* layout = new QHBoxLayout(this);
    layout->setContentsMargins(12, 0, 12, 0);
    layout->setSpacing(10);

    auto* logo = makeLabel(QStringLiteral("q"), nullptr, this);
    logo->setObjectName("logo");
    logo->setAlignment(Qt::AlignCenter);
    logo->setFixedSize(20, 20);
    layout->addWidget(logo);

    auto* workspace = new QWidget(this);
    workspace->setObjectName("ws");
    setAttribute(Qt::WA_StyledBackground, true);
    auto* ws_layout = new QHBoxLayout(workspace);
    ws_layout->setContentsMargins(10, 0, 8, 0);
    ws_layout->setSpacing(6);
    auto* ws_text = makeLabel(QStringLiteral("日内交易"), "text2", workspace);
    ws_layout->addWidget(ws_text);
    ws_layout->addWidget(new Chevron(tokens.muted, workspace));
    workspace->setCursor(Qt::PointingHandCursor);
    workspace->setToolTip(QStringLiteral("工作区（M6 支持多工作区）"));
    layout->addWidget(workspace);

    auto* search_wrap = new QWidget(this);
    search_wrap->setObjectName("searchWrap");
    setAttribute(Qt::WA_StyledBackground, true);
    auto* search_layout = new QHBoxLayout(search_wrap);
    search_layout->setContentsMargins(10, 0, 8, 0);
    search_layout->setSpacing(6);
    search_layout->addWidget(makeIconLabel(QStringLiteral("search"), tokens.muted, 14, search_wrap));
    search_ = new QLineEdit(search_wrap);
    search_->setObjectName("search");
    search_->setFrame(false);
    search_->setPlaceholderText(QStringLiteral("搜索合约 / 命令"));
    search_->setClearButtonEnabled(false);
    search_layout->addWidget(search_, 1);
    search_layout->addWidget(makeLabel(QStringLiteral("Ctrl K"), "hint", search_wrap));
    layout->addWidget(search_wrap, 1);

    source_pill_ = makeLabel(QString(), nullptr, this);
    source_pill_->setObjectName("pill");
    source_pill_->setFixedHeight(22);
    source_pill_->setAlignment(Qt::AlignCenter);
    source_pill_->setText(QStringLiteral("数据湖"));
    source_pill_->setToolTip(QStringLiteral("当前数据来源"));
    layout->addWidget(source_pill_);

    auto* conn = new QWidget(this);
    auto* conn_layout = new QHBoxLayout(conn);
    conn_layout->setContentsMargins(0, 0, 0, 0);
    conn_layout->setSpacing(6);
    conn_icon_ = makeIconLabel(QStringLiteral("connection"), tokens.muted, 12, conn);
    conn_icon_->setVisible(false);
    conn_text_ = makeLabel(QStringLiteral("行情未连接"), "muted", conn);
    conn_layout->addWidget(conn_icon_);
    conn_layout->addWidget(conn_text_);
    layout->addWidget(conn);

    auto* refresh = makeToolButton(QStringLiteral("refresh"), tokens.text2, QStringLiteral("重新加载当前合约"), this);
    connect(refresh, &QToolButton::clicked, this, &TopBar::refreshRequested);
    layout->addWidget(refresh);

    auto* settings = makeToolButton(QStringLiteral("settings"), tokens.text2, QStringLiteral("设置"), this);
    connect(settings, &QToolButton::clicked, this, &TopBar::settingsRequested);
    layout->addWidget(settings);

    connect(search_, &QLineEdit::textChanged, this, &TopBar::searchChanged);
}

void TopBar::setSourceText(const QString& text)
{
    source_pill_->setText(text);
}

void TopBar::setConnected(bool connected, const QString& text)
{
    conn_icon_->setVisible(true);
    conn_icon_->setPixmap(renderPixmap(QStringLiteral("connection"), connected ? t_.down : t_.muted, 12,
                                       devicePixelRatioF()));
    conn_text_->setText(text);
    conn_text_->setProperty("role", connected ? "text2" : "muted");
    repolish(conn_text_);
}

void TopBar::setSearchPlaceholder(const QString& text)
{
    search_->setPlaceholderText(text);
}

}  // namespace qft::ui
