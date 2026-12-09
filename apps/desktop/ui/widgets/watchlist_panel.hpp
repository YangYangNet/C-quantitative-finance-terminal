#pragma once

#include <QString>
#include <QVector>
#include <QWidget>

#include "ui/theme/theme.hpp"

class QLabel;
class QTableView;
class QTabBar;

namespace qft::ui {

class WatchlistModel;

// 自选面板：分组 tab + 行情表。表里只显示已加载过行情的合约的最新价，
// 没加载过的显示占位符——不编造数据。
class WatchlistPanel : public QWidget {
    Q_OBJECT

public:
    struct Row {
        QString symbol;
        QString name;
        QString exchange;
        double last = 0.0;
        double change_pct = 0.0;
        bool has_quote = false;
    };

    explicit WatchlistPanel(const ThemeTokens& tokens, QWidget* parent = nullptr);

    // 重建整个列表（合约元数据变化时调用）。
    void setRows(const QVector<Row>& rows);
    // 刷新某一行行情；没找到就忽略。
    void updateQuote(const QString& symbol, double last, double change_pct);

    void setCurrentSymbol(const QString& symbol);
    QString currentSymbol() const;
    void setFilter(const QString& text);

signals:
    void symbolActivated(const QString& symbol);

private:
    void rebuild_groups();
    void on_row_activated(const QModelIndex& index);

    WatchlistModel* model_ = nullptr;
    QTableView* table_ = nullptr;
    QTabBar* groups_ = nullptr;
    QLabel* count_ = nullptr;
    QString current_;
    QVector<Row> rows_;
};

}  // namespace qft::ui
