#include "ui/widgets/audit_models.hpp"

#include <qft/core/decimal.hpp>
#include <qft/domain/order_event.hpp>
#include <qft/storage/order_store.hpp>
#include <qft/storage/trade_store.hpp>

#include <QDateTime>
#include <QFont>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QPainter>
#include <QStringList>
#include <QPalette>
#include <QStyleOptionViewItem>

#include <algorithm>
#include <cstdint>
#include <string_view>

namespace qft::ui {
namespace {

constexpr std::int64_t kScale = 100000000;
constexpr std::size_t kMaxRows = 1000;

QString fixed8(std::int64_t raw, int decimals = 2) {
    const bool negative = raw < 0;
    const std::uint64_t magnitude =
        negative ? static_cast<std::uint64_t>(-(raw + 1)) + 1U : static_cast<std::uint64_t>(raw);
    const QString whole = QString::number(magnitude / static_cast<std::uint64_t>(kScale));
    if (decimals <= 0) return negative ? QStringLiteral("-") + whole : whole;
    const QString frac = QString::number(magnitude % static_cast<std::uint64_t>(kScale))
                             .rightJustified(8, QLatin1Char('0'))
                             .left(decimals);
    return (negative ? QStringLiteral("-") : QString()) + whole + QLatin1Char('.') + frac;
}

QString format_time(std::int64_t ns) {
    const qint64 seconds = static_cast<qint64>(ns / 1000000000LL);
    return QDateTime::fromSecsSinceEpoch(seconds).toString(QStringLiteral("HH:mm:ss"));
}

QString side_text(const std::optional<std::int64_t>& side, AuditTone* tone) {
    if (!side.has_value()) return QStringLiteral("未记录");
    if (*side == static_cast<std::int64_t>(qft::domain::Side::Buy)) {
        if (tone != nullptr) *tone = AuditTone::Up;
        return QStringLiteral("买");
    }
    if (*side == static_cast<std::int64_t>(qft::domain::Side::Sell)) {
        if (tone != nullptr) *tone = AuditTone::Down;
        return QStringLiteral("卖");
    }
    return QString::number(*side);
}

QString offset_text(const std::optional<std::int64_t>& offset) {
    if (!offset.has_value()) return QStringLiteral("未记录");
    switch (static_cast<qft::domain::Offset>(*offset)) {
        case qft::domain::Offset::Open:
            return QStringLiteral("开仓");
        case qft::domain::Offset::Close:
            return QStringLiteral("平仓");
        case qft::domain::Offset::CloseToday:
            return QStringLiteral("平今");
        case qft::domain::Offset::Auto:
            return QStringLiteral("自动");
    }
    return QString::number(*offset);
}

AuditTone status_tone(qft::domain::OrderStatus status) {
    using qft::domain::OrderStatus;
    switch (status) {
        case OrderStatus::Filled:
        case OrderStatus::Canceled:
        case OrderStatus::Expired:
            return AuditTone::Muted;
        case OrderStatus::PartiallyFilled:
            return AuditTone::Warn;
        case OrderStatus::Rejected:
        case OrderStatus::Unknown:
            return AuditTone::Danger;
        case OrderStatus::Submitted:
        case OrderStatus::Accepted:
        case OrderStatus::PendingSubmit:
        case OrderStatus::PendingCancel:
            return AuditTone::Accent;
        case OrderStatus::Created:
            return AuditTone::Normal;
    }
    return AuditTone::Normal;
}

// 界面中文映射；domain 的英文字符串是线上/审计格式，不能改。
QString status_text_cn(qft::domain::OrderStatus status) {
    using qft::domain::OrderStatus;
    switch (status) {
        case OrderStatus::Created: return QStringLiteral("未提交");
        case OrderStatus::PendingSubmit: return QStringLiteral("待提交");
        case OrderStatus::Submitted: return QStringLiteral("已发送");
        case OrderStatus::Accepted: return QStringLiteral("已报");
        case OrderStatus::PartiallyFilled: return QStringLiteral("部分成交");
        case OrderStatus::PendingCancel: return QStringLiteral("撤单中");
        case OrderStatus::Unknown: return QStringLiteral("未知");
        case OrderStatus::Filled: return QStringLiteral("已成");
        case OrderStatus::Canceled: return QStringLiteral("已撤");
        case OrderStatus::Rejected: return QStringLiteral("已拒");
        case OrderStatus::Expired: return QStringLiteral("已过期");
    }
    return QStringLiteral("未知");
}

AuditTone event_tone(const qft::domain::OrderEventData& data) {
    if (std::get_if<qft::domain::FillEvent>(&data) != nullptr) return AuditTone::Up;
    if (std::get_if<qft::domain::RejectEvent>(&data) != nullptr ||
        std::get_if<qft::domain::SendFailEvent>(&data) != nullptr) {
        return AuditTone::Danger;
    }
    if (std::get_if<qft::domain::CancelEvent>(&data) != nullptr ||
        std::get_if<qft::domain::CanceledEvent>(&data) != nullptr ||
        std::get_if<qft::domain::TimeoutEvent>(&data) != nullptr) {
        return AuditTone::Warn;
    }
    (void)data;
    return AuditTone::Muted;
}

QString event_detail(const qft::domain::OrderEventData& data) {
    using qft::domain::OrderEventData;
    const std::string_view type = qft::domain::event_type_name(data);
    QString text = QString::fromUtf8(type.data(), static_cast<qsizetype>(type.size()));
    if (const auto* fill = std::get_if<qft::domain::FillEvent>(&data)) {
        text += QStringLiteral(" qty=%1 price=%2 trade=%3")
                    .arg(fill->cumulative_qty.v)
                    .arg(fixed8(fill->price.v.raw()))
                    .arg(QString::fromStdString(fill->broker_trade_id));
    } else if (const auto* reject = std::get_if<qft::domain::RejectEvent>(&data)) {
        text += QStringLiteral(" reason=") + QString::fromStdString(reject->reason);
    } else if (const auto* fail = std::get_if<qft::domain::SendFailEvent>(&data)) {
        text += QStringLiteral(" reason=") + QString::fromStdString(fail->reason);
    }
    return text;
}

void append_warning(AuditSnapshot* snapshot, const QString& text) {
    if (!snapshot->warning.isEmpty()) snapshot->warning += QLatin1Char('\n');
    snapshot->warning += text;
}

void load_positions(AuditSnapshot* snapshot, const qft::storage::StoredDailyReport& report) {
    snapshot->report_updated_ts_ns = report.updated_ts_ns;
    QJsonParseError parse_error{};
    const QJsonDocument document =
        QJsonDocument::fromJson(QByteArray::fromStdString(report.payload), &parse_error);
    if (parse_error.error != QJsonParseError::NoError || !document.isObject()) {
        append_warning(snapshot, QStringLiteral("日报 JSON 无法解析，持仓页保持空态"));
        return;
    }
    const QJsonObject object = document.object();
    snapshot->trading_day = object.value(QStringLiteral("trading_day")).toString();
    const QJsonArray positions = object.value(QStringLiteral("positions")).toArray();
    for (const QJsonValue& value : positions) {
        if (!value.isObject()) continue;
        const QJsonObject item = value.toObject();
        snapshot->positions.push_back(PositionViewRow{
            static_cast<std::int64_t>(item.value(QStringLiteral("qty")).toInt()),
            item.value(QStringLiteral("instrument")).toString(), snapshot->trading_day});
    }
}

}  // namespace

AuditSnapshot loadAuditSnapshot(const std::filesystem::path& audit_db) {
    AuditSnapshot snapshot;
    std::error_code ec;
    if (!std::filesystem::exists(audit_db, ec)) {
        snapshot.warning = QStringLiteral("未找到审计库 %1（用 --audit-db 指定 qft-trade 的 --db 路径）")
                               .arg(QString::fromStdString(audit_db.string()));
        return snapshot;
    }

    auto opened = qft::storage::OrderStore::open_read_only(audit_db);
    if (!opened) {
        // 老库缺新列时只读打开会失败：迁移一次，之后仍按只读路径访问。
        auto migrated = qft::storage::OrderStore::open(audit_db);
        if (!migrated) {
            snapshot.warning = QStringLiteral("打开审计库失败：%1")
                                   .arg(QString::fromStdString(opened.error().message));
            return snapshot;
        }
        opened = std::move(*migrated);
        append_warning(&snapshot, QStringLiteral("审计库已升级到当前 schema（补建只读列）"));
    }
    qft::storage::OrderStore store = std::move(*opened);

    auto order_rows = store.load_order_rows(kMaxRows);
    if (!order_rows) {
        append_warning(&snapshot, QStringLiteral("读取订单快照失败：%1")
                                      .arg(QString::fromStdString(order_rows.error().message)));
    } else {
        for (const qft::storage::StoredOrderRow& row : *order_rows) {
            OrderViewRow view;
            view.ts_ns = row.updated_ts_ns;
            view.time = format_time(row.updated_ts_ns);
            view.instrument =
                row.instrument_symbol.has_value()
                    ? QString::fromStdString(*row.instrument_symbol)
                    : QStringLiteral("#%1").arg(QString::fromStdString(row.instrument));
            view.side = side_text(row.side, &view.side_tone);
            view.offset = offset_text(row.offset);
            view.price = row.limit_price_raw.has_value() ? fixed8(*row.limit_price_raw)
                                                         : QStringLiteral("未记录");
            view.qty = row.qty.has_value() ? QString::number(*row.qty)
                                           : QStringLiteral("未记录");
            view.filled = QString::number(row.filled);
            view.status = static_cast<qft::domain::OrderStatus>(row.status);
            view.status_text = status_text_cn(view.status);
            view.order_no = QString::number(row.order_ref);
            view.client_tag = QString::fromStdString(row.client_tag);
            view.cancellable = qft::domain::cancel_action_for(view.status) ==
                               qft::domain::CancelAction::Send;
            snapshot.orders.push_back(std::move(view));
        }
    }

    auto trades = qft::storage::load_recent_trades(store, kMaxRows);
    if (!trades) {
        append_warning(&snapshot, QStringLiteral("读取成交投影失败：%1")
                                      .arg(QString::fromStdString(trades.error().message)));
    } else {
        for (const qft::storage::TradeRow& row : *trades) {
            TradeViewRow view;
            view.ts_ns = row.ts_ns;
            view.time = format_time(row.ts_ns);
            view.instrument =
                row.instrument_symbol.has_value()
                    ? QString::fromStdString(*row.instrument_symbol)
                    : (row.instrument.empty() ? QStringLiteral("—")
                                              : QStringLiteral("#%1").arg(QString::fromStdString(row.instrument)));
            view.side = side_text(row.side, &view.side_tone);
            view.offset = offset_text(row.offset);
            view.price = fixed8(row.price_raw);
            view.qty = QString::number(row.qty);
            view.trade_id = row.broker_trade_id.empty() ? QStringLiteral("—")
                                                        : QString::fromStdString(row.broker_trade_id);
            view.order_no = QString::number(row.order_id);
            snapshot.trades.push_back(std::move(view));
        }
    }

    auto events = store.load_event_rows(kMaxRows);
    if (!events) {
        append_warning(&snapshot, QStringLiteral("读取审计事件失败：%1")
                                      .arg(QString::fromStdString(events.error().message)));
    } else {
        for (const qft::storage::StoredEventRow& row : *events) {
            auto decoded = qft::storage::decode_event_payload(row.payload);
            if (!decoded) {
                append_warning(&snapshot, QStringLiteral("事件 seq=%1 解码失败，日志页已跳过")
                                              .arg(row.event_seq));
                continue;
            }
            LogViewRow view;
            view.seq = static_cast<std::int64_t>(row.event_seq);
            view.time = format_time(row.ts_ns);
            view.level = QStringLiteral("AUDIT");
            view.source = QString::number(row.order_ref);
            view.message = QStringLiteral("seq=%1 %2").arg(row.event_seq).arg(event_detail(*decoded));
            view.tone = event_tone(*decoded);
            snapshot.events.push_back(std::move(view));
        }
    }

    auto report = store.load_latest_daily_report();
    if (!report) {
        append_warning(&snapshot, QStringLiteral("读取日报失败：%1")
                                      .arg(QString::fromStdString(report.error().message)));
    } else if (report->has_value()) {
        load_positions(&snapshot, report->value());
    }
    return snapshot;
}

AuditLoadResult loadAuditSnapshotIfChanged(const std::filesystem::path& audit_db,
                                           const AuditWatermark& watermark) {
    AuditLoadResult result;
    auto store = qft::storage::OrderStore::open_read_only(audit_db);
    if (!store) {
        // 缺库/老库都交给全量路径处理：它有明确的 warning 与一次性迁移兜底。
        result.changed = true;
        result.snapshot = loadAuditSnapshot(audit_db);
        return result;
    }
    auto max_seq = store->max_event_seq();
    auto report = store->load_latest_daily_report();
    if (!max_seq || !report) {
        result.changed = true;
        result.snapshot = loadAuditSnapshot(audit_db);
        return result;
    }
    result.watermark.event_seq = *max_seq;
    result.watermark.report_updated_ts_ns =
        report->has_value() ? report->value().updated_ts_ns : 0;
    if (*max_seq <= watermark.event_seq &&
        result.watermark.report_updated_ts_ns == watermark.report_updated_ts_ns) {
        return result;  // changed=false：UI 连 model reset 都不做
    }
    result.snapshot = loadAuditSnapshot(audit_db);
    result.changed = true;
    return result;
}

QString auditSnapshotSignature(const AuditSnapshot& snapshot) {
    QString signature = QStringLiteral("%1/%2/%3/%4|%5|%6")
                            .arg(static_cast<qulonglong>(snapshot.orders.size()))
                            .arg(static_cast<qulonglong>(snapshot.trades.size()))
                            .arg(static_cast<qulonglong>(snapshot.positions.size()))
                            .arg(static_cast<qulonglong>(snapshot.events.size()))
                            .arg(snapshot.warning)
                            .arg(snapshot.trading_day);
    // orders/trades 由 SQL DESC LIMIT 返回，front() 才是最新一行；
    // events 按 seq 升序，back() 才是最新一条。
    if (!snapshot.orders.empty()) {
        signature += QStringLiteral("|o%1|%2")
                         .arg(snapshot.orders.front().ts_ns)
                         .arg(snapshot.orders.front().status_text);
    }
    if (!snapshot.trades.empty()) {
        signature += QStringLiteral("|t%1").arg(snapshot.trades.front().ts_ns);
    }
    if (!snapshot.events.empty()) {
        signature += QStringLiteral("|e%1").arg(snapshot.events.back().seq);
    }
    return signature;
}

void TableModelBase::setFilter(const QString& text) {
    const QString trimmed = text.trimmed();
    if (filter_ == trimmed) return;
    beginResetModel();
    filter_ = trimmed;
    refilter();
    endResetModel();
}

bool TableModelBase::matches(const QString& haystack) const {
    return filter_.isEmpty() || haystack.contains(filter_, Qt::CaseInsensitive);
}

void OrderTableModel::setRows(std::vector<OrderViewRow> rows) {
    beginResetModel();
    all_ = std::move(rows);
    refilter();
    endResetModel();
}

void OrderTableModel::refilter() {
    rows_.clear();
    for (const OrderViewRow& row : all_) {
        if (matches(row.instrument) || matches(row.order_no) || matches(row.client_tag)) {
            rows_.push_back(row);
        }
    }
}

const OrderViewRow& OrderTableModel::row(int index) const {
    return rows_[static_cast<std::size_t>(index)];
}

int OrderTableModel::rowCount(const QModelIndex& parent) const {
    return parent.isValid() ? 0 : static_cast<int>(rows_.size());
}

int OrderTableModel::columnCount(const QModelIndex& parent) const {
    return parent.isValid() ? 0 : 10;
}

QVariant OrderTableModel::data(const QModelIndex& index, int role) const {
    if (!index.isValid() || index.row() >= static_cast<int>(rows_.size())) return {};
    const OrderViewRow& row = rows_[static_cast<std::size_t>(index.row())];
    if (role == MonoRole) {
        return index.column() >= 4 && index.column() <= 8;
    }
    if (role == ToneRole) {
        switch (index.column()) {
            case 2:
                return static_cast<int>(row.side_tone);
            case 7:
                return static_cast<int>(status_tone(row.status));
            case 9:
                return static_cast<int>(AuditTone::Muted);
            default:
                return static_cast<int>(AuditTone::Normal);
        }
    }
    if (role == Qt::TextAlignmentRole) {
        return index.column() >= 4 && index.column() <= 8
                   ? QVariant(static_cast<int>(Qt::AlignRight | Qt::AlignVCenter))
                   : QVariant(static_cast<int>(Qt::AlignLeft | Qt::AlignVCenter));
    }
    if (role != Qt::DisplayRole) return {};
    switch (index.column()) {
        case 0: return row.time;
        case 1: return row.instrument;
        case 2: return row.side;
        case 3: return row.offset;
        case 4: return row.price;
        case 5: return row.qty;
        case 6: return row.filled;
        case 7: return row.status_text;
        case 8: return row.order_no;
        case 9: return row.cancellable ? QStringLiteral("撤单（P2）") : QString();
        default: return {};
    }
}

QVariant OrderTableModel::headerData(int section, Qt::Orientation orientation, int role) const {
    if (orientation != Qt::Horizontal || role != Qt::DisplayRole) return {};
    static const QStringList headers{QStringLiteral("时间"),   QStringLiteral("合约"),
                                     QStringLiteral("方向"),   QStringLiteral("开平"),
                                     QStringLiteral("价格"),   QStringLiteral("数量"),
                                     QStringLiteral("已成"),   QStringLiteral("状态"),
                                     QStringLiteral("订单号"), QStringLiteral("操作")};
    return section >= 0 && section < headers.size() ? headers[section] : QVariant{};
}

void TradeTableModel::setRows(std::vector<TradeViewRow> rows) {
    beginResetModel();
    all_ = std::move(rows);
    refilter();
    endResetModel();
}

void TradeTableModel::refilter() {
    rows_.clear();
    for (const TradeViewRow& row : all_) {
        if (matches(row.instrument) || matches(row.trade_id) || matches(row.order_no)) {
            rows_.push_back(row);
        }
    }
}

int TradeTableModel::rowCount(const QModelIndex& parent) const {
    return parent.isValid() ? 0 : static_cast<int>(rows_.size());
}

int TradeTableModel::columnCount(const QModelIndex& parent) const {
    return parent.isValid() ? 0 : 8;
}

QVariant TradeTableModel::data(const QModelIndex& index, int role) const {
    if (!index.isValid() || index.row() >= static_cast<int>(rows_.size())) return {};
    const TradeViewRow& row = rows_[static_cast<std::size_t>(index.row())];
    if (role == MonoRole) return index.column() == 0 || index.column() >= 4;
    if (role == ToneRole) {
        if (index.column() == 2) return static_cast<int>(row.side_tone);
        return static_cast<int>(AuditTone::Normal);
    }
    if (role == Qt::TextAlignmentRole) {
        const bool right = index.column() == 0 || index.column() >= 4;
        return QVariant(static_cast<int>(right ? Qt::AlignRight | Qt::AlignVCenter
                                               : Qt::AlignLeft | Qt::AlignVCenter));
    }
    if (role != Qt::DisplayRole) return {};
    switch (index.column()) {
        case 0: return row.time;
        case 1: return row.instrument;
        case 2: return row.side;
        case 3: return row.offset;
        case 4: return row.price;
        case 5: return row.qty;
        case 6: return row.trade_id;
        case 7: return row.order_no;
        default: return {};
    }
}

QVariant TradeTableModel::headerData(int section, Qt::Orientation orientation, int role) const {
    if (orientation != Qt::Horizontal || role != Qt::DisplayRole) return {};
    static const QStringList headers{QStringLiteral("时间"),     QStringLiteral("合约"),
                                     QStringLiteral("方向"),     QStringLiteral("开平"),
                                     QStringLiteral("成交价"),   QStringLiteral("手数"),
                                     QStringLiteral("成交编号"), QStringLiteral("订单号")};
    return section >= 0 && section < headers.size() ? headers[section] : QVariant{};
}

void PositionTableModel::setRows(std::vector<PositionViewRow> rows) {
    beginResetModel();
    all_ = std::move(rows);
    refilter();
    endResetModel();
}

void PositionTableModel::refilter() {
    rows_.clear();
    for (const PositionViewRow& row : all_) {
        if (matches(row.instrument) || matches(row.trading_day)) rows_.push_back(row);
    }
}

int PositionTableModel::rowCount(const QModelIndex& parent) const {
    return parent.isValid() ? 0 : static_cast<int>(rows_.size());
}

int PositionTableModel::columnCount(const QModelIndex& parent) const {
    return parent.isValid() ? 0 : 3;
}

QVariant PositionTableModel::data(const QModelIndex& index, int role) const {
    if (!index.isValid() || index.row() >= static_cast<int>(rows_.size())) return {};
    const PositionViewRow& row = rows_[static_cast<std::size_t>(index.row())];
    if (role == MonoRole) return index.column() == 1;
    if (role == ToneRole) {
        if (index.column() == 1) {
            return row.qty > 0 ? static_cast<int>(AuditTone::Up)
                               : row.qty < 0 ? static_cast<int>(AuditTone::Down)
                                             : static_cast<int>(AuditTone::Muted);
        }
        return static_cast<int>(AuditTone::Normal);
    }
    if (role == Qt::TextAlignmentRole) {
        return QVariant(static_cast<int>(index.column() == 1
                                             ? Qt::AlignRight | Qt::AlignVCenter
                                             : Qt::AlignLeft | Qt::AlignVCenter));
    }
    if (role != Qt::DisplayRole) return {};
    switch (index.column()) {
        case 0: return row.instrument;
        case 1: return row.qty > 0 ? QStringLiteral("+%1").arg(row.qty) : QString::number(row.qty);
        case 2: return row.trading_day.isEmpty() ? QStringLiteral("—") : row.trading_day;
        default: return {};
    }
}

QVariant PositionTableModel::headerData(int section, Qt::Orientation orientation, int role) const {
    if (orientation != Qt::Horizontal || role != Qt::DisplayRole) return {};
    static const QStringList headers{QStringLiteral("合约"), QStringLiteral("净持仓"),
                                     QStringLiteral("数据交易日")};
    return section >= 0 && section < headers.size() ? headers[section] : QVariant{};
}

void LogTableModel::setAuditRows(std::vector<LogViewRow> rows) {
    has_audit_ = true;
    audit_ = std::move(rows);
    rebuild();
}

void LogTableModel::appendRuntime(const QString& level, const QString& message) {
    LogViewRow row;
    row.time = QDateTime::currentDateTime().toString(QStringLiteral("HH:mm:ss.zzz"));
    row.level = level;
    row.source = QStringLiteral("app");
    row.message = message;
    row.tone = level == QStringLiteral("ERROR")   ? AuditTone::Danger
               : level == QStringLiteral("WARN")  ? AuditTone::Warn
               : level == QStringLiteral("AUDIT") ? AuditTone::Accent
                                                   : AuditTone::Muted;
    runtime_.push_back(std::move(row));
    if (runtime_.size() > 2000) {
        runtime_.erase(runtime_.begin(), runtime_.end() - 2000);
    }
    rebuild();
}

void LogTableModel::clearRuntime() {
    runtime_.clear();
    rebuild();
}

bool LogTableModel::hasAuditRows() const {
    return has_audit_ && !audit_.empty();
}

void LogTableModel::refilter() {
    rows_.clear();
    for (const LogViewRow& row : audit_) {
        if (matches(row.message) || matches(row.level) || matches(row.source)) rows_.push_back(row);
    }
    for (const LogViewRow& row : runtime_) {
        if (matches(row.message) || matches(row.level) || matches(row.source)) rows_.push_back(row);
    }
}

void LogTableModel::rebuild() {
    beginResetModel();
    refilter();
    endResetModel();
}

int LogTableModel::rowCount(const QModelIndex& parent) const {
    return parent.isValid() ? 0 : static_cast<int>(rows_.size());
}

int LogTableModel::columnCount(const QModelIndex& parent) const {
    return parent.isValid() ? 0 : 4;
}

QVariant LogTableModel::data(const QModelIndex& index, int role) const {
    if (!index.isValid() || index.row() >= static_cast<int>(rows_.size())) return {};
    const LogViewRow& row = rows_[static_cast<std::size_t>(index.row())];
    if (role == MonoRole) return index.column() == 0 || index.column() == 2;
    if (role == ToneRole) return static_cast<int>(index.column() == 2 ? row.tone : AuditTone::Normal);
    if (role == Qt::TextAlignmentRole) {
        return QVariant(static_cast<int>(Qt::AlignLeft | Qt::AlignVCenter));
    }
    if (role != Qt::DisplayRole) return {};
    switch (index.column()) {
        case 0: return row.time;
        case 1: return row.level;
        case 2: return row.source;
        case 3: return row.message;
        default: return {};
    }
}

QVariant LogTableModel::headerData(int section, Qt::Orientation orientation, int role) const {
    if (orientation != Qt::Horizontal || role != Qt::DisplayRole) return {};
    static const QStringList headers{QStringLiteral("时间"), QStringLiteral("级别"),
                                     QStringLiteral("来源"), QStringLiteral("内容")};
    return section >= 0 && section < headers.size() ? headers[section] : QVariant{};
}

AuditTableDelegate::AuditTableDelegate(const ThemeTokens& tokens, QObject* parent)
    : QStyledItemDelegate(parent), t_(tokens) {}

void AuditTableDelegate::paint(QPainter* painter, const QStyleOptionViewItem& option,
                               const QModelIndex& index) const {
    QStyleOptionViewItem view = option;
    initStyleOption(&view, index);
    if (index.data(MonoRole).toBool()) {
        QFont font = view.font;
        font.setFamily(QStringLiteral("Cascadia Mono"));
        font.setPixelSize(11);
        view.font = font;
    }
    const int alignment = index.data(Qt::TextAlignmentRole).toInt();
    if (alignment != 0) {
        view.displayAlignment = static_cast<Qt::Alignment>(alignment);
    }
    switch (static_cast<AuditTone>(index.data(ToneRole).toInt())) {
        case AuditTone::Muted: view.palette.setColor(QPalette::Text, t_.muted); break;
        case AuditTone::Up: view.palette.setColor(QPalette::Text, t_.up); break;
        case AuditTone::Down: view.palette.setColor(QPalette::Text, t_.down); break;
        case AuditTone::Warn: view.palette.setColor(QPalette::Text, t_.warn); break;
        case AuditTone::Danger: view.palette.setColor(QPalette::Text, t_.danger); break;
        case AuditTone::Accent: view.palette.setColor(QPalette::Text, t_.accent); break;
        case AuditTone::Normal: break;
    }
    QStyledItemDelegate::paint(painter, view, index);
}

}  // namespace qft::ui
