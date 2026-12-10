#pragma once

#include <QWidget>

#include "ui/theme/theme.hpp"
#include "ui/widgets/audit_models.hpp"

class QLabel;
class QLineEdit;
class QPushButton;
class QStackedWidget;
class QTabBar;
class QTableView;

namespace qft::ui {

// 底部工作区：委托 / 成交 / 持仓 / 日志。前三页读审计库（qft-trade 写、
// qfterm 只读），日志页合并运行期消息与 order_events 审计事件。
// 数据缺失时显示“未找到/未记录”，不编造成交或持仓。
class BottomDock : public QWidget {
    Q_OBJECT

public:
    explicit BottomDock(const ThemeTokens& tokens, QWidget* parent = nullptr);

    void appendLog(const QString& line);
    void clearLog();
    void setActiveTab(int index);
    [[nodiscard]] int activeTab() const;
    void setAuditSnapshot(const AuditSnapshot& snapshot);

private:
    QWidget* make_table_page(const QString& empty_text, QTableView** view_out,
                             QLabel** empty_out, QStackedWidget** stack_out);
    void apply_filter(const QString& text);
    void refresh_counts();

    QTabBar* tabs_ = nullptr;
    QStackedWidget* pages_ = nullptr;
    QStackedWidget* orders_stack_ = nullptr;
    QStackedWidget* trades_stack_ = nullptr;
    QStackedWidget* positions_stack_ = nullptr;
    QStackedWidget* logs_stack_ = nullptr;
    QLineEdit* filter_edit_ = nullptr;
    QPushButton* filter_chip_ = nullptr;
    QTableView* orders_view_ = nullptr;
    QTableView* trades_view_ = nullptr;
    QTableView* positions_view_ = nullptr;
    QTableView* logs_view_ = nullptr;
    QLabel* orders_empty_ = nullptr;
    QLabel* trades_empty_ = nullptr;
    QLabel* positions_empty_ = nullptr;
    QLabel* logs_empty_ = nullptr;
    OrderTableModel* orders_model_ = nullptr;
    TradeTableModel* trades_model_ = nullptr;
    PositionTableModel* positions_model_ = nullptr;
    LogTableModel* logs_model_ = nullptr;
    QString last_warning_;
};

}  // namespace qft::ui
