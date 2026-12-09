#pragma once

#include <QWidget>

#include "ui/theme/theme.hpp"

class QLabel;
class QPushButton;

namespace qft::ui {

// 右侧栏：下单 + 持仓 + 当前合约的数据覆盖情况。
// 下单区完整保留布局，但控件全部禁用并明确标注"未接入"——桌面端目前只连行情，
// 不连交易通道（M6 才接 CTP 交易），展示一个能点但下单无效的表单是不诚实的。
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
