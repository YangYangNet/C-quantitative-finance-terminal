#include "ui/widgets/status_bar.hpp"

#include <QHBoxLayout>
#include <QLabel>
#include <QTimer>

#include "ui/icons.hpp"
#include "ui/widgets/common.hpp"

namespace qft::ui {

StatusBar::StatusBar(const ThemeTokens& tokens, QWidget* parent)
    : QWidget(parent), t_(tokens)
{
    setObjectName("statusBar");
    setAttribute(Qt::WA_StyledBackground, true);
    setFixedHeight(26);

    auto* layout = new QHBoxLayout(this);
    layout->setContentsMargins(12, 0, 12, 0);
    layout->setSpacing(8);

    feed_icon_ = makeIconLabel(QStringLiteral("connection"), tokens.muted, 12, this);
    feed_icon_->setObjectName("feedIcon");
    feed_icon_->hide();
    layout->addWidget(feed_icon_);

    feed_text_ = makeLabel(QStringLiteral("行情未连接"), "muted", this);
    feed_text_->setObjectName("feedStatus");
    layout->addWidget(feed_text_);

    layout->addWidget(makeDivider(this));
    queue_ = makeLabel(QStringLiteral("队列 0"), "muted", this);
    layout->addWidget(queue_);
    layout->addWidget(makeDivider(this));
    gaps_ = makeLabel(QStringLiteral("缺口 0"), "muted", this);
    layout->addWidget(gaps_);
    layout->addWidget(makeDivider(this));
    recording_ = makeLabel(QStringLiteral("录制关闭"), "muted", this);
    layout->addWidget(recording_);

    layout->addStretch(1);
    info_ = makeLabel(QString(), "muted", this);
    layout->addWidget(info_);
    clock_ = makeLabel(QString(), "mono", this);
    layout->addWidget(clock_);
}

void StatusBar::set_state_icon(const QString& state)
{
    if (state == QStringLiteral("ok")) {
        feed_icon_->hide();
        return;
    }
    const QString name = state == QStringLiteral("bad") ? QStringLiteral("failure") : QStringLiteral("warning");
    const QColor tint = state == QStringLiteral("bad") ? t_.danger : t_.warn;
    feed_icon_->setPixmap(renderPixmap(name, tint, 12, devicePixelRatioF()));
    feed_icon_->setFixedSize(12, 12);
    feed_icon_->show();
}

void StatusBar::setFeedState(const QString& state, const QString& text, const QString& tooltip)
{
    set_state_icon(state);
    feed_text_->setText(text);
    feed_text_->setProperty("role",
                            state == QStringLiteral("bad") ? "down"
                            : state == QStringLiteral("warn") ? "warn"
                                                              : "muted");
    feed_text_->setToolTip(tooltip);
    repolish(feed_text_);
}

void StatusBar::setGaps(int gaps)
{
    gaps_->setText(QStringLiteral("缺口 %1").arg(gaps));
    gaps_->setProperty("role", gaps > 0 ? "warn" : "muted");
    repolish(gaps_);
}

void StatusBar::setQueue(int queued)
{
    queue_->setText(QStringLiteral("队列 %1").arg(queued));
    queue_->setProperty("role", queued > 0 ? "warn" : "muted");
    repolish(queue_);
}

void StatusBar::setRecording(bool recording)
{
    recording_->setText(recording ? QStringLiteral("录制中") : QStringLiteral("录制关闭"));
    recording_->setProperty("role", recording ? "text2" : "muted");
    repolish(recording_);
}

void StatusBar::setInfo(const QString& text)
{
    persistent_info_ = text;
    ++message_generation_;
    info_->setText(text);
    info_->setProperty("role", "muted");
    repolish(info_);
}

void StatusBar::showMessage(const QString& text, int timeout_ms)
{
    const int generation = ++message_generation_;
    info_->setText(text);
    info_->setProperty("role", "text2");
    repolish(info_);
    if (timeout_ms <= 0) return;
    QTimer::singleShot(timeout_ms, this, [this, generation]() {
        if (generation != message_generation_) return;
        info_->setText(persistent_info_);
        info_->setProperty("role", "muted");
        repolish(info_);
    });
}

void StatusBar::setClock(const QString& text)
{
    clock_->setText(text);
}

}  // namespace qft::ui
