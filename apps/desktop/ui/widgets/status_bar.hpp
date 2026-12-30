#pragma once

#include <QWidget>

#include "ui/theme/theme.hpp"

class QLabel;

namespace qft::ui {

// 底部状态栏：左侧行情/连接/缺口状态，右侧数据与时钟。
// 正常态不显示图标（用户界面.md §6.7），只有异常才亮图标。
class StatusBar : public QWidget {
    Q_OBJECT

public:
    explicit StatusBar(const ThemeTokens& tokens, QWidget* parent = nullptr);

    // state: "ok" | "warn" | "bad"
    void setFeedState(const QString& state, const QString& text, const QString& tooltip = QString());
    void setGaps(int gaps);
    void setQueue(int queued);
    void setRecording(bool recording);
    void setInfo(const QString& text);
    void setClock(const QString& text);
    // 临时提示（等价 QStatusBar::showMessage）：timeout_ms 后回到 setInfo 的内容。
    void showMessage(const QString& text, int timeout_ms = 0);

private:
    void set_state_icon(const QString& state);

    const ThemeTokens t_;
    QLabel* feed_icon_ = nullptr;
    QLabel* feed_text_ = nullptr;
    QLabel* queue_ = nullptr;
    QLabel* gaps_ = nullptr;
    QLabel* recording_ = nullptr;
    QLabel* info_ = nullptr;
    QLabel* clock_ = nullptr;
    QString persistent_info_;
    int message_generation_ = 0;
};

}  // namespace qft::ui
