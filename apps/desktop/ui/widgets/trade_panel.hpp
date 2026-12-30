#pragma once

#include <QWidget>

#include "ui/theme/theme.hpp"

class QLabel;
class QPushButton;

namespace qft::ui {

// 右侧栏：当前合约、数据覆盖情况与虚拟账户预留位。
// 不进市场，不放真实下单表单；决策模型面板与虚拟账本在 P4 接入。
class TradePanel : public QWidget {
    Q_OBJECT

public:
    explicit TradePanel(const ThemeTokens& tokens, QWidget* parent = nullptr);

    void setInstrument(const QString& symbol, const QString& name, const QString& exchange);
    void setLastPrice(double price, double change_pct);
    void setDataInfo(int bars, int visible, const QString& source, qint64 load_ms, int gaps);

private:
    QLabel* symbol_ = nullptr;
    QLabel* name_ = nullptr;
    QLabel* exchange_ = nullptr;
    QLabel* price_ = nullptr;
    QLabel* data_bars_ = nullptr;
    QLabel* data_source_ = nullptr;
    QLabel* data_gaps_ = nullptr;
};

}  // namespace qft::ui
