#pragma once

#include <QString>
#include <QStringList>
#include <QWidget>

#include "ui/theme/theme.hpp"

class QLabel;
class QPushButton;
class QHBoxLayout;

class CandleWidget;

namespace qft::ui {

// 图表面板 = 头栏（合约/OHLC/指标）+ 工具栏（周期/指标开关）+ 画布。
// 头栏固定在图表上方，K 线绘制本身仍由 CandleWidget 负责（LOD 逻辑不变）。
class ChartPanel : public QWidget {
    Q_OBJECT

public:
    explicit ChartPanel(const ThemeTokens& tokens, QWidget* parent = nullptr);

    CandleWidget* chart() const { return chart_; }

    void setInstrument(const QString& symbol, const QString& name, const QString& exchange);
    // prev_close 用于算涨跌；没有昨收（首根 K 线）就传 0 表示不显示。
    void setBar(double open, double high, double low, double close, double prev_close);
    void setIndicators(double ma5, double ma10, double ma20);
    void clearBar();

    void setTimeframes(const QStringList& timeframes, const QString& current);
    void setCurrentTimeframe(const QString& timeframe);
    void setMaChecked(bool checked);
    void setVolChecked(bool checked);

signals:
    void timeframeActivated(const QString& timeframe);
    void maToggled(bool checked);
    void volToggled(bool checked);

private:
    void apply_active(QPushButton* button, bool active);

    QLabel* symbol_label_ = nullptr;
    QLabel* name_label_ = nullptr;
    QLabel* exchange_label_ = nullptr;
    QLabel* ohlc_label_ = nullptr;
    QLabel* change_label_ = nullptr;
    QLabel* ma5_label_ = nullptr;
    QLabel* ma10_label_ = nullptr;
    QLabel* ma20_label_ = nullptr;
    QWidget* timeframe_row_ = nullptr;
    QHBoxLayout* timeframe_layout_ = nullptr;
    QPushButton* ma_chip_ = nullptr;
    QPushButton* vol_chip_ = nullptr;
    CandleWidget* chart_ = nullptr;
    ThemeTokens t_;
    QStringList timeframes_;
    QString current_timeframe_;
};

}  // namespace qft::ui
