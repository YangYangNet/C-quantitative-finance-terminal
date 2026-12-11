#pragma once

#include <QAbstractTableModel>
#include <QStyledItemDelegate>

#include <qft/domain/order.hpp>

#include "ui/theme/theme.hpp"

#include <filesystem>
#include <vector>

class QPainter;
class QStyleOptionViewItem;

namespace qft::ui {

// 单元格语义色。delegate 只认这个枚举，颜色一律从 ThemeTokens 取。
enum class AuditTone { Normal, Muted, Up, Down, Warn, Danger, Accent };

enum AuditDataRole {
    MonoRole = Qt::UserRole + 1,
    ToneRole,
};

// 模型里放的是已经格式化好的展示值；数值仍保留原始 int64，避免 double 丢精度。
struct OrderViewRow {
    std::int64_t ts_ns{0};
    qft::domain::OrderStatus status{qft::domain::OrderStatus::Created};
    QString time;
    QString instrument;
    QString side;
    AuditTone side_tone{AuditTone::Normal};
    QString offset;
    QString price;
    QString qty;
    QString filled;
    QString status_text;
    QString order_no;
    QString client_tag;
    bool cancellable{false};
};

struct TradeViewRow {
    std::int64_t ts_ns{0};
    QString time;
    QString instrument;
    QString side;
    AuditTone side_tone{AuditTone::Normal};
    QString offset;
    QString price;
    QString qty;
    QString trade_id;
    QString order_no;
};

struct PositionViewRow {
    std::int64_t qty{0};
    QString instrument;
    QString trading_day;
};

struct LogViewRow {
    std::int64_t seq{0};
    QString time;
    QString level;
    QString source;
    QString message;
    AuditTone tone{AuditTone::Muted};
};

// 增量水位：事件 seq 单调，日报按 updated_ts_ns 覆盖写，两侧都要看。
struct AuditWatermark {
    qft::domain::EventSeq event_seq{0};
    std::int64_t report_updated_ts_ns{0};
};

struct AuditSnapshot {
    std::vector<OrderViewRow> orders;
    std::vector<TradeViewRow> trades;
    std::vector<PositionViewRow> positions;
    std::vector<LogViewRow> events;
    QString trading_day;
    QString warning;  // 数据源异常：界面必须显示，不得伪装成“空数据”
    std::int64_t report_updated_ts_ns{0};  // 日报水位（覆盖写，不带 event_seq）
};

struct AuditLoadResult {
    AuditSnapshot snapshot;
    AuditWatermark watermark;
    bool changed{false};
};

// 只读加载审计库。文件不存在时返回空快照 + warning，不新建数据库、不编造数据。
// 每张表只保留最近 1000 行（§9.4 的全量模型上限）。
[[nodiscard]] AuditSnapshot loadAuditSnapshot(const std::filesystem::path& audit_db);

// 增量刷新签名：orders/trades 是按时间倒序返回的，必须取 front()；
// events 是按 seq 升序返回的，取 back()。取反会用最旧一行当水位，
// “行数不变但状态变了”将永远刷不出来。
[[nodiscard]] QString auditSnapshotSignature(const AuditSnapshot& snapshot);

// 增量入口：先用只读连接查 MAX(event_seq) 与日报时间，水位没动就不做快照，
// 供后台线程每秒调用；有变化才重新构造四张表的数据。
[[nodiscard]] AuditLoadResult loadAuditSnapshotIfChanged(
    const std::filesystem::path& audit_db, const AuditWatermark& watermark);

class TableModelBase : public QAbstractTableModel {
    Q_OBJECT

public:
    explicit TableModelBase(QObject* parent = nullptr) : QAbstractTableModel(parent) {}
    void setFilter(const QString& text);

protected:
    [[nodiscard]] bool matches(const QString& haystack) const;
    virtual void refilter() = 0;

    QString filter_;
};

class OrderTableModel : public TableModelBase {
    Q_OBJECT

public:
    using TableModelBase::TableModelBase;
    void setRows(std::vector<OrderViewRow> rows);
    [[nodiscard]] const OrderViewRow& row(int index) const;

    [[nodiscard]] int rowCount(const QModelIndex& parent = {}) const override;
    [[nodiscard]] int columnCount(const QModelIndex& parent = {}) const override;
    [[nodiscard]] QVariant data(const QModelIndex& index, int role = Qt::DisplayRole) const override;
    [[nodiscard]] QVariant headerData(int section, Qt::Orientation orientation,
                                      int role = Qt::DisplayRole) const override;

private:
    void refilter() override;

    std::vector<OrderViewRow> all_;
    std::vector<OrderViewRow> rows_;
};

class TradeTableModel : public TableModelBase {
    Q_OBJECT

public:
    using TableModelBase::TableModelBase;
    void setRows(std::vector<TradeViewRow> rows);

    [[nodiscard]] int rowCount(const QModelIndex& parent = {}) const override;
    [[nodiscard]] int columnCount(const QModelIndex& parent = {}) const override;
    [[nodiscard]] QVariant data(const QModelIndex& index, int role = Qt::DisplayRole) const override;
    [[nodiscard]] QVariant headerData(int section, Qt::Orientation orientation,
                                      int role = Qt::DisplayRole) const override;

private:
    void refilter() override;

    std::vector<TradeViewRow> all_;
    std::vector<TradeViewRow> rows_;
};

class PositionTableModel : public TableModelBase {
    Q_OBJECT

public:
    using TableModelBase::TableModelBase;
    void setRows(std::vector<PositionViewRow> rows);

    [[nodiscard]] int rowCount(const QModelIndex& parent = {}) const override;
    [[nodiscard]] int columnCount(const QModelIndex& parent = {}) const override;
    [[nodiscard]] QVariant data(const QModelIndex& index, int role = Qt::DisplayRole) const override;
    [[nodiscard]] QVariant headerData(int section, Qt::Orientation orientation,
                                      int role = Qt::DisplayRole) const override;

private:
    void refilter() override;

    std::vector<PositionViewRow> all_;
    std::vector<PositionViewRow> rows_;
};

class LogTableModel : public TableModelBase {
    Q_OBJECT

public:
    using TableModelBase::TableModelBase;
    void setAuditRows(std::vector<LogViewRow> rows);
    void appendRuntime(const QString& level, const QString& message);
    void clearRuntime();
    [[nodiscard]] bool hasAuditRows() const;

    [[nodiscard]] int rowCount(const QModelIndex& parent = {}) const override;
    [[nodiscard]] int columnCount(const QModelIndex& parent = {}) const override;
    [[nodiscard]] QVariant data(const QModelIndex& index, int role = Qt::DisplayRole) const override;
    [[nodiscard]] QVariant headerData(int section, Qt::Orientation orientation,
                                      int role = Qt::DisplayRole) const override;

private:
    void refilter() override;
    void rebuild();

    std::vector<LogViewRow> audit_;
    std::vector<LogViewRow> runtime_;
    std::vector<LogViewRow> rows_;
    bool has_audit_ = false;
};

// 统一 delegate：数字列等宽右对齐，状态/方向/级别按 token 上色；
// 不在 data() 里塞 HTML，也不在业务代码里 setStyleSheet。
class AuditTableDelegate : public QStyledItemDelegate {
    Q_OBJECT

public:
    explicit AuditTableDelegate(const ThemeTokens& tokens, QObject* parent = nullptr);
    void paint(QPainter* painter, const QStyleOptionViewItem& option,
               const QModelIndex& index) const override;

private:
    ThemeTokens t_;
};

}  // namespace qft::ui
