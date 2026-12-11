#include <qft/storage/order_store.hpp>

#include <qft/domain/order_event.hpp>

#include <sqlite3.h>

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <map>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace qft::storage {
namespace {

using namespace qft::domain;

using qft::core::Error;
using qft::core::Result;
using qft::core::Status;
using qft::core::make_error;

Result<void> fail(Status code, std::string message) {
  return Result<void>::fail(make_error(code, std::move(message)));
}

void push_u8(std::vector<std::uint8_t>& out, std::uint8_t value) { out.push_back(value); }

void push_u32(std::vector<std::uint8_t>& out, std::uint32_t value) {
  for (int i = 0; i < 4; ++i) {
    out.push_back(static_cast<std::uint8_t>((value >> (8 * i)) & 0xFFU));
  }
}

void push_i64(std::vector<std::uint8_t>& out, std::int64_t value) {
  const auto bits = static_cast<std::uint64_t>(value);
  for (int i = 0; i < 8; ++i) {
    out.push_back(static_cast<std::uint8_t>((bits >> (8 * i)) & 0xFFULL));
  }
}

bool push_str(std::vector<std::uint8_t>& out, std::string_view text) {
  if (text.size() > std::numeric_limits<std::uint32_t>::max()) return false;
  push_u32(out, static_cast<std::uint32_t>(text.size()));
  out.insert(out.end(), text.begin(), text.end());
  return true;
}

Result<std::vector<std::uint8_t>> too_long() {
  return Result<std::vector<std::uint8_t>>::fail(
      make_error(Status::internal_error, "事件字符串超过 payload 长度上限"));
}

struct Reader {
  const std::vector<std::uint8_t>& bytes;
  std::size_t pos{0};

  [[nodiscard]] bool take(std::size_t n) noexcept {
    if (n > bytes.size() - pos) return false;
    pos += n;
    return true;
  }
  [[nodiscard]] Result<std::uint8_t> u8() {
    if (!take(1)) return Result<std::uint8_t>::fail(make_error(Status::internal_error, "事件 payload 截断"));
    return Result<std::uint8_t>::ok(bytes[pos - 1]);
  }
  [[nodiscard]] Result<std::uint32_t> u32() {
    if (!take(4)) return Result<std::uint32_t>::fail(make_error(Status::internal_error, "事件 payload 截断"));
    std::uint32_t value = 0;
    for (int i = 0; i < 4; ++i) {
      value |= static_cast<std::uint32_t>(bytes[pos - 4 + i]) << (8 * i);
    }
    return Result<std::uint32_t>::ok(value);
  }
  [[nodiscard]] Result<std::int64_t> i64() {
    if (!take(8)) return Result<std::int64_t>::fail(make_error(Status::internal_error, "事件 payload 截断"));
    std::uint64_t bits = 0;
    for (int i = 0; i < 8; ++i) {
      bits |= static_cast<std::uint64_t>(bytes[pos - 8 + i]) << (8 * i);
    }
    return Result<std::int64_t>::ok(static_cast<std::int64_t>(bits));
  }
  [[nodiscard]] Result<std::string> str() {
    auto size = u32();
    if (!size) return Result<std::string>::fail(size.error());
    if (!take(*size)) {
      return Result<std::string>::fail(make_error(Status::internal_error, "事件 payload 字符串截断"));
    }
    return Result<std::string>::ok(
        std::string{reinterpret_cast<const char*>(bytes.data() + pos - *size), *size});
  }
};

Result<void> exec(sqlite3* db, const char* sql) {
  char* raw_error = nullptr;
  const int rc = sqlite3_exec(db, sql, nullptr, nullptr, &raw_error);
  if (rc == SQLITE_OK) return Result<void>::ok();
  const std::string message = raw_error != nullptr ? raw_error : sqlite3_errmsg(db);
  sqlite3_free(raw_error);
  return fail(Status::internal_error, std::string{"SQLite 执行失败: "} + message);
}

class Statement {
 public:
  Statement() = default;
  ~Statement() {
    if (stmt_ != nullptr) sqlite3_finalize(stmt_);
  }
  Statement(Statement&& other) noexcept : stmt_(other.stmt_) { other.stmt_ = nullptr; }
  Statement& operator=(Statement&& other) noexcept {
    if (this != &other) {
      if (stmt_ != nullptr) sqlite3_finalize(stmt_);
      stmt_ = other.stmt_;
      other.stmt_ = nullptr;
    }
    return *this;
  }
  Statement(const Statement&) = delete;
  Statement& operator=(const Statement&) = delete;

  [[nodiscard]] static Result<Statement> prepare(sqlite3* db, const char* sql) {
    Statement stmt;
    const int rc = sqlite3_prepare_v2(db, sql, -1, &stmt.stmt_, nullptr);
    if (rc != SQLITE_OK) {
      return Result<Statement>::fail(
          make_error(Status::internal_error, std::string{"SQLite 预处理失败: "} + sqlite3_errmsg(db)));
    }
    return Result<Statement>::ok(std::move(stmt));
  }

  [[nodiscard]] sqlite3_stmt* get() const noexcept { return stmt_; }

 private:
  sqlite3_stmt* stmt_{nullptr};
};

Result<void> bind_i64(const Statement& stmt, int index, std::int64_t value) {
  if (sqlite3_bind_int64(stmt.get(), index, value) == SQLITE_OK) return Result<void>::ok();
  return fail(Status::internal_error, "SQLite 绑定整数失败");
}

Result<void> bind_text(const Statement& stmt, int index, std::string_view text) {
  if (text.size() > static_cast<std::size_t>(std::numeric_limits<int>::max())) {
    return fail(Status::internal_error, "SQLite 绑定文本过长");
  }
  if (sqlite3_bind_text(stmt.get(), index, text.data(), static_cast<int>(text.size()),
                        SQLITE_TRANSIENT) == SQLITE_OK) {
    return Result<void>::ok();
  }
  return fail(Status::internal_error, "SQLite 绑定文本失败");
}

Result<void> bind_blob(const Statement& stmt, int index, const std::vector<std::uint8_t>& bytes) {
  static const std::uint8_t kEmpty = 0;
  const void* data = bytes.empty() ? static_cast<const void*>(&kEmpty)
                                   : static_cast<const void*>(bytes.data());
  if (sqlite3_bind_blob(stmt.get(), index, data, static_cast<int>(bytes.size()),
                        SQLITE_TRANSIENT) == SQLITE_OK) {
    return Result<void>::ok();
  }
  return fail(Status::internal_error, "SQLite 绑定 BLOB 失败");
}

Result<void> done(const Statement& stmt) {
  const int rc = sqlite3_step(stmt.get());
  if (rc == SQLITE_DONE) return Result<void>::ok();
  return fail(Status::internal_error, std::string{"SQLite 写入失败: "} + sqlite3_errmsg(sqlite3_db_handle(stmt.get())));
}

Result<bool> has_order_column(sqlite3* db, std::string_view name) {
  auto stmt = Statement::prepare(
      db, "SELECT COUNT(*) FROM pragma_table_info('orders') WHERE name=?;");
  if (!stmt) return Result<bool>::fail(stmt.error());
  auto bound = bind_text(*stmt, 1, name);
  if (!bound) return Result<bool>::fail(bound.error());
  if (sqlite3_step(stmt->get()) != SQLITE_ROW) {
    return Result<bool>::fail(make_error(
        Status::internal_error, std::string{"检查 orders 列失败: "} + sqlite3_errmsg(db)));
  }
  return Result<bool>::ok(sqlite3_column_int(stmt->get(), 0) > 0);
}

// 老库没有 priced_qty 列：一次性迁移出"已定价手数"。老快照里均价覆盖
// filled - unpriced_filled 手；更老的库连 unpriced_filled 都没有，则均价覆盖
// 全部 filled。迁移只在 open 时做一次，运行期定价进度一律显式单调推进。
Result<void> ensure_priced_qty_column(sqlite3* db) {
  auto has_priced = has_order_column(db, "priced_qty");
  if (!has_priced) return has_priced.error();
  if (*has_priced) return Result<void>::ok();
  auto added = exec(db, "ALTER TABLE orders ADD COLUMN priced_qty INTEGER NOT NULL DEFAULT 0;");
  if (!added) return added.error();
  auto has_unpriced = has_order_column(db, "unpriced_filled");
  if (!has_unpriced) return has_unpriced.error();
  return exec(db, *has_unpriced
                      ? "UPDATE orders SET priced_qty = MAX(0, filled - unpriced_filled);"
                      : "UPDATE orders SET priced_qty = filled;");
}

std::string column_text(sqlite3_stmt* stmt, int index) {
  const auto* text = reinterpret_cast<const char*>(sqlite3_column_text(stmt, index));
  return text == nullptr ? std::string{} : std::string{text};
}

std::optional<std::int64_t> optional_i64(sqlite3_stmt* stmt, int index) {
  if (sqlite3_column_type(stmt, index) == SQLITE_NULL) return std::nullopt;
  return sqlite3_column_int64(stmt, index);
}

std::optional<std::string> optional_text(sqlite3_stmt* stmt, int index) {
  if (sqlite3_column_type(stmt, index) == SQLITE_NULL) return std::nullopt;
  return column_text(stmt, index);
}

// 老库的 orders 表只有恢复所需字段；UI 对账需要的方向/开平/数量/限价/创建时间
// 用可空列补上。留 NULL 表示“老库未记录”，不能填 0 假装买入/open 或价格 0。
Result<StoredEventRow> read_event_row(sqlite3_stmt* stmt) {
  StoredEventRow row;
  row.event_seq = sqlite3_column_int64(stmt, 0);
  row.order_ref = sqlite3_column_int64(stmt, 1);
  row.event_type = column_text(stmt, 2);
  const auto* blob = static_cast<const std::uint8_t*>(sqlite3_column_blob(stmt, 3));
  const int bytes = sqlite3_column_bytes(stmt, 3);
  if (blob != nullptr && bytes > 0) row.payload.assign(blob, blob + bytes);
  row.ts_ns = sqlite3_column_int64(stmt, 4);
  return Result<StoredEventRow>::ok(std::move(row));
}

Result<void> ensure_order_meta_columns(sqlite3* db) {
  static constexpr const char* kColumns[] = {"side", "offset_kind", "order_qty",
                                             "limit_price_raw", "created_ts_ns"};
  for (const char* name : kColumns) {
    auto exists = has_order_column(db, name);
    if (!exists) return exists.error();
    if (!*exists) {
      const std::string sql = std::string{"ALTER TABLE orders ADD COLUMN "} + name + " INTEGER;";
      auto added = exec(db, sql.c_str());
      if (!added) return added.error();
    }
  }
  return Result<void>::ok();
}

std::string to_dec_string(std::int64_t ns) { return std::to_string(ns); }

std::string snapshot_problem(OrderId ref, std::string_view field, std::string_view expected,
                             std::string_view actual) {
  std::ostringstream os;
  os << "order_ref=" << ref << " 字段=" << field << " 期望=" << expected << " 实际=" << actual;
  return os.str();
}

}  // namespace

Result<std::vector<std::uint8_t>> encode_event_payload(const OrderEventData& data) {
  std::vector<std::uint8_t> out;
  if (std::get_if<SubmitEvent>(&data) != nullptr) {
    push_u8(out, 0);
  } else if (std::get_if<SentEvent>(&data) != nullptr) {
    push_u8(out, 1);
  } else if (const auto* e_sendfail = std::get_if<SendFailEvent>(&data)) {
    push_u8(out, 2);
    if (!push_str(out, e_sendfail->reason)) return too_long();
  } else if (std::get_if<AckEvent>(&data) != nullptr) {
    push_u8(out, 3);
  } else if (const auto* e_ackfill = std::get_if<AckFillEvent>(&data)) {
    push_u8(out, 4);
    push_i64(out, e_ackfill->cumulative_qty.v);
    push_i64(out, e_ackfill->price.v.raw());
    push_i64(out, e_ackfill->trade_count);
  } else if (const auto* e_reject = std::get_if<RejectEvent>(&data)) {
    push_u8(out, 5);
    if (!push_str(out, e_reject->reason)) return too_long();
  } else if (std::get_if<TimeoutEvent>(&data) != nullptr) {
    push_u8(out, 6);
  } else if (const auto* e_fill = std::get_if<FillEvent>(&data)) {
    push_u8(out, 7);
    push_i64(out, e_fill->cumulative_qty.v);
    push_i64(out, e_fill->price.v.raw());
    if (!push_str(out, e_fill->broker_trade_id)) return too_long();
    push_i64(out, e_fill->trade_count);
  } else if (std::get_if<CancelEvent>(&data) != nullptr) {
    push_u8(out, 8);
  } else if (std::get_if<CanceledEvent>(&data) != nullptr) {
    push_u8(out, 9);
  } else if (std::get_if<ExpireEvent>(&data) != nullptr) {
    push_u8(out, 10);
  } else if (const auto* e_query = std::get_if<QueryEvent>(&data)) {
    push_u8(out, 11);
    push_u8(out, static_cast<std::uint8_t>(e_query->confirmed));
    push_i64(out, e_query->cumulative_qty.v);
    push_i64(out, e_query->price.v.raw());
    if (!push_str(out, e_query->reason)) return too_long();
  } else {
    return Result<std::vector<std::uint8_t>>::fail(
        make_error(Status::internal_error, "未知事件类型，无法编码"));
  }
  return Result<std::vector<std::uint8_t>>::ok(std::move(out));
}

Result<OrderEventData> decode_event_payload(const std::vector<std::uint8_t>& payload) {
  Reader reader{payload, 0};
  auto code = reader.u8();
  if (!code) return Result<OrderEventData>::fail(code.error());
  switch (*code) {
    case 0:
      return Result<OrderEventData>::ok(OrderEventData{SubmitEvent{}});
    case 1:
      return Result<OrderEventData>::ok(OrderEventData{SentEvent{}});
    case 2: {
      auto reason = reader.str();
      if (!reason) return Result<OrderEventData>::fail(reason.error());
      return Result<OrderEventData>::ok(OrderEventData{SendFailEvent{std::move(*reason)}});
    }
    case 3:
      return Result<OrderEventData>::ok(OrderEventData{AckEvent{}});
    case 4: {
      auto qty = reader.i64();
      auto price = reader.i64();
      auto count = reader.i64();
      if (!qty) return Result<OrderEventData>::fail(qty.error());
      if (!price) return Result<OrderEventData>::fail(price.error());
      if (!count) return Result<OrderEventData>::fail(count.error());
      return Result<OrderEventData>::ok(OrderEventData{AckFillEvent{
          qft::domain::Qty{*qty}, qft::domain::Price{qft::core::Decimal::from_raw(*price)}, *count}});
    }
    case 5: {
      auto reason = reader.str();
      if (!reason) return Result<OrderEventData>::fail(reason.error());
      return Result<OrderEventData>::ok(OrderEventData{RejectEvent{std::move(*reason)}});
    }
    case 6:
      return Result<OrderEventData>::ok(OrderEventData{TimeoutEvent{}});
    case 7: {
      auto qty = reader.i64();
      auto price = reader.i64();
      auto trade_id = reader.str();
      auto count = reader.i64();
      if (!qty) return Result<OrderEventData>::fail(qty.error());
      if (!price) return Result<OrderEventData>::fail(price.error());
      if (!trade_id) return Result<OrderEventData>::fail(trade_id.error());
      if (!count) return Result<OrderEventData>::fail(count.error());
      return Result<OrderEventData>::ok(OrderEventData{
          FillEvent{qft::domain::Qty{*qty}, qft::domain::Price{qft::core::Decimal::from_raw(*price)},
                    std::move(*trade_id), *count}});
    }
    case 8:
      return Result<OrderEventData>::ok(OrderEventData{CancelEvent{}});
    case 9:
      return Result<OrderEventData>::ok(OrderEventData{CanceledEvent{}});
    case 10:
      return Result<OrderEventData>::ok(OrderEventData{ExpireEvent{}});
    case 11: {
      auto confirmed = reader.u8();
      auto qty = reader.i64();
      auto price = reader.i64();
      auto reason = reader.str();
      if (!confirmed) return Result<OrderEventData>::fail(confirmed.error());
      if (!qty) return Result<OrderEventData>::fail(qty.error());
      if (!price) return Result<OrderEventData>::fail(price.error());
      if (!reason) return Result<OrderEventData>::fail(reason.error());
      return Result<OrderEventData>::ok(OrderEventData{QueryEvent{
          static_cast<qft::domain::OrderStatus>(*confirmed), qft::domain::Qty{*qty},
          qft::domain::Price{qft::core::Decimal::from_raw(*price)}, std::move(*reason)}});
    }
    default:
      return Result<OrderEventData>::fail(
          make_error(Status::internal_error, "未知事件 payload 类型码"));
  }
}

struct OrderStore::Impl {
  sqlite3* db{nullptr};
  ~Impl() {
    if (db != nullptr) sqlite3_close(db);
  }
};

OrderStore::OrderStore(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}
OrderStore::~OrderStore() = default;
OrderStore::OrderStore(OrderStore&&) noexcept = default;
OrderStore& OrderStore::operator=(OrderStore&&) noexcept = default;

Result<OrderStore> OrderStore::open(const std::filesystem::path& path) {
  sqlite3* raw = nullptr;
  const auto u8_path = path.u8string();  // C++20 起是 u8string，SQLite 要 UTF-8 char*
  const std::string utf8_path{reinterpret_cast<const char*>(u8_path.data()), u8_path.size()};
  const int rc = sqlite3_open_v2(utf8_path.c_str(), &raw,
                                 SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE, nullptr);
  if (rc != SQLITE_OK) {
    const std::string message = raw != nullptr ? sqlite3_errmsg(raw) : "无法分配 SQLite 连接";
    if (raw != nullptr) sqlite3_close(raw);
    return Result<OrderStore>::fail(make_error(Status::internal_error, "打开订单库失败: " + message));
  }
  std::unique_ptr<Impl> impl{new Impl{raw}};
  auto wal = exec(raw, "PRAGMA journal_mode=WAL; PRAGMA synchronous=NORMAL; PRAGMA busy_timeout=5000;");
  if (!wal) return Result<OrderStore>::fail(wal.error());
  auto schema = exec(raw, R"SQL(
CREATE TABLE IF NOT EXISTS orders (
  order_ref     INTEGER PRIMARY KEY,
  client_tag    TEXT NOT NULL UNIQUE,
  instrument    TEXT NOT NULL,
  status        INTEGER NOT NULL,
  filled        INTEGER NOT NULL,
  avg_price     INTEGER NOT NULL,
  priced_qty      INTEGER NOT NULL DEFAULT 0,
  updated_ts_ns INTEGER NOT NULL,
  side INTEGER,
  offset_kind INTEGER,
  order_qty INTEGER,
  limit_price_raw INTEGER,
  created_ts_ns INTEGER
);
CREATE TABLE IF NOT EXISTS order_events (
  event_seq   INTEGER PRIMARY KEY,
  order_ref   INTEGER NOT NULL,
  event_type  TEXT NOT NULL,
  payload     BLOB NOT NULL,
  ts_ns       INTEGER NOT NULL
);
CREATE INDEX IF NOT EXISTS idx_order_events_ref ON order_events(order_ref, event_seq);
CREATE TABLE IF NOT EXISTS instrument_refs (
  instrument_id INTEGER PRIMARY KEY,
  symbol        TEXT NOT NULL,
  exchange      TEXT NOT NULL DEFAULT ''
);
CREATE TABLE IF NOT EXISTS daily_reports (trading_day TEXT PRIMARY KEY, payload TEXT NOT NULL, updated_ts_ns INTEGER NOT NULL);
)SQL");
  if (!schema) return Result<OrderStore>::fail(schema.error());
  auto migrated = ensure_priced_qty_column(raw);
  if (!migrated) return Result<OrderStore>::fail(migrated.error());
  auto meta = ensure_order_meta_columns(raw);
  if (!meta) return Result<OrderStore>::fail(meta.error());
  return Result<OrderStore>::ok(OrderStore{std::move(impl)});
}

Result<OrderStore> OrderStore::open_read_only(const std::filesystem::path& path) {
  sqlite3* raw = nullptr;
  const auto u8_path = path.u8string();
  const std::string utf8_path{reinterpret_cast<const char*>(u8_path.data()), u8_path.size()};
  const int rc = sqlite3_open_v2(utf8_path.c_str(), &raw, SQLITE_OPEN_READONLY, nullptr);
  if (rc != SQLITE_OK) {
    const std::string message = raw != nullptr ? sqlite3_errmsg(raw) : "无法分配只读连接";
    if (raw != nullptr) sqlite3_close(raw);
    return Result<OrderStore>::fail(
        make_error(Status::internal_error, "只读打开订单库失败: " + message));
  }
  // 不执行 PRAGMA journal_mode / CREATE TABLE：那两句会抢写锁，UI 只读不该碰。
  return Result<OrderStore>::ok(OrderStore{std::unique_ptr<Impl>{new Impl{raw}}});
}

Result<void> OrderStore::write_batch(const std::vector<OrderEvent>& events,
                                     const std::vector<Order>& orders) {
  sqlite3* db = impl_->db;
  auto begin = exec(db, "BEGIN IMMEDIATE;");
  if (!begin) return begin.error();

  auto event_stmt = Statement::prepare(db,
      "INSERT OR IGNORE INTO order_events(event_seq, order_ref, event_type, payload, ts_ns) "
      "VALUES (?, ?, ?, ?, ?);");
  if (!event_stmt) {
    (void)exec(db, "ROLLBACK;");
    return event_stmt.error();
  }
  auto order_stmt = Statement::prepare(db,
      "INSERT INTO orders(order_ref, client_tag, instrument, status, filled, avg_price, "
      "priced_qty, updated_ts_ns, side, offset_kind, order_qty, limit_price_raw, created_ts_ns) "
      "VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?) "
      "ON CONFLICT(order_ref) DO UPDATE SET "
      "client_tag=excluded.client_tag, instrument=excluded.instrument, status=excluded.status, "
      "filled=excluded.filled, avg_price=excluded.avg_price, "
      "priced_qty=excluded.priced_qty, "
      "updated_ts_ns=excluded.updated_ts_ns, side=excluded.side, "
      "offset_kind=excluded.offset_kind, order_qty=excluded.order_qty, "
      "limit_price_raw=excluded.limit_price_raw, created_ts_ns=excluded.created_ts_ns;");
  if (!order_stmt) {
    (void)exec(db, "ROLLBACK;");
    return order_stmt.error();
  }

  for (const OrderEvent& ev : events) {
    auto payload = encode_event_payload(ev.data);
    if (!payload) {
      (void)exec(db, "ROLLBACK;");
      return payload.error();
    }
    auto r1 = bind_i64(*event_stmt, 1, static_cast<std::int64_t>(ev.seq));
    auto r2 = bind_i64(*event_stmt, 2, static_cast<std::int64_t>(ev.order_id));
    auto r3 = bind_text(*event_stmt, 3, qft::domain::event_type_name(ev.data));
    auto r4 = bind_blob(*event_stmt, 4, *payload);
    auto r5 = bind_i64(*event_stmt, 5, ev.ts.time_since_epoch().count());
    if (!r1 || !r2 || !r3 || !r4 || !r5) {
      (void)exec(db, "ROLLBACK;");
      return !r1 ? r1.error() : !r2 ? r2.error() : !r3 ? r3.error() : !r4 ? r4.error() : r5.error();
    }
    auto write = done(*event_stmt);
    if (!write) {
      (void)exec(db, "ROLLBACK;");
      return write.error();
    }
    sqlite3_reset(event_stmt->get());
    sqlite3_clear_bindings(event_stmt->get());
  }

  for (const Order& order : orders) {
    auto r1 = bind_i64(*order_stmt, 1, static_cast<std::int64_t>(order.id));
    auto r2 = bind_text(*order_stmt, 2, order.client_id.view());
    auto r3 = bind_text(*order_stmt, 3, std::to_string(order.instrument));
    auto r4 = bind_i64(*order_stmt, 4, static_cast<std::int64_t>(order.status));
    auto r5 = bind_i64(*order_stmt, 5, order.filled.v);
    auto r6 = bind_i64(*order_stmt, 6, order.avg_fill_price.raw());
    auto r7 = bind_i64(*order_stmt, 7, order.priced_qty.v);
    auto r8 = bind_i64(*order_stmt, 8, order.last_update_ts.time_since_epoch().count());
    auto r9 = bind_i64(*order_stmt, 9, static_cast<std::int64_t>(order.side));
    auto r10 = bind_i64(*order_stmt, 10, static_cast<std::int64_t>(order.offset));
    auto r11 = bind_i64(*order_stmt, 11, order.qty.v);
    auto r12 = bind_i64(*order_stmt, 12, order.price.v.raw());
    auto r13 = bind_i64(*order_stmt, 13, order.created_ts.time_since_epoch().count());
    const Result<void>* first_error = nullptr;
    for (const Result<void>* result : {&r1, &r2, &r3, &r4, &r5, &r6, &r7,
                                       &r8, &r9, &r10, &r11, &r12, &r13}) {
      if (!*result) {
        first_error = result;
        break;
      }
    }
    if (first_error != nullptr) {
      (void)exec(db, "ROLLBACK;");
      return first_error->error();
    }
    auto write = done(*order_stmt);
    if (!write) {
      (void)exec(db, "ROLLBACK;");
      return write.error();
    }
    sqlite3_reset(order_stmt->get());
    sqlite3_clear_bindings(order_stmt->get());
  }

  auto commit = exec(db, "COMMIT;");
  if (!commit) {
    (void)exec(db, "ROLLBACK;");
    return commit.error();
  }
  return Result<void>::ok();
}

Result<std::vector<StoredEventRow>> OrderStore::load_event_rows(std::size_t limit,
                                                                std::string_view event_type) const {
  std::string sql = "SELECT event_seq, order_ref, event_type, payload, ts_ns FROM order_events";
  if (!event_type.empty()) sql += " WHERE event_type=?";
  // 全量路径必须保持 ASC（恢复依赖）；带 limit 的 UI 路径先 DESC LIMIT，
  // 再由调用方反转，避免把上万条事件先读进内存再截断。
  sql += limit > 0 ? " ORDER BY event_seq DESC LIMIT ?;" : " ORDER BY event_seq;";
  auto stmt = Statement::prepare(impl_->db, sql.c_str());
  if (!stmt) return Result<std::vector<StoredEventRow>>::fail(stmt.error());
  int bound = 1;
  if (!event_type.empty()) {
    auto typed = bind_text(*stmt, bound++, event_type);
    if (!typed) return Result<std::vector<StoredEventRow>>::fail(typed.error());
  }
  if (limit > 0) {
    auto sized = bind_i64(*stmt, bound, static_cast<std::int64_t>(limit));
    if (!sized) return Result<std::vector<StoredEventRow>>::fail(sized.error());
  }
  std::vector<StoredEventRow> rows;
  while (true) {
    const int rc = sqlite3_step(stmt->get());
    if (rc == SQLITE_DONE) break;
    if (rc != SQLITE_ROW) {
      return Result<std::vector<StoredEventRow>>::fail(make_error(
          Status::internal_error, std::string{"读取事件表失败: "} + sqlite3_errmsg(impl_->db)));
    }
    auto row = read_event_row(stmt->get());
    if (!row) return Result<std::vector<StoredEventRow>>::fail(row.error());
    rows.push_back(std::move(*row));
  }
  if (limit > 0) std::reverse(rows.begin(), rows.end());
  return Result<std::vector<StoredEventRow>>::ok(std::move(rows));
}

Result<std::optional<StoredEventRow>> OrderStore::load_event_row_before(
    OrderId order_ref, qft::domain::EventSeq before_seq, std::string_view event_type) const {
  auto stmt = Statement::prepare(
      impl_->db,
      "SELECT event_seq, order_ref, event_type, payload, ts_ns FROM order_events "
      "WHERE order_ref=? AND event_seq<? AND event_type=? ORDER BY event_seq DESC LIMIT 1;");
  if (!stmt) return Result<std::optional<StoredEventRow>>::fail(stmt.error());
  auto r1 = bind_i64(*stmt, 1, static_cast<std::int64_t>(order_ref));
  auto r2 = bind_i64(*stmt, 2, static_cast<std::int64_t>(before_seq));
  auto r3 = bind_text(*stmt, 3, event_type);
  if (!r1) return Result<std::optional<StoredEventRow>>::fail(r1.error());
  if (!r2) return Result<std::optional<StoredEventRow>>::fail(r2.error());
  if (!r3) return Result<std::optional<StoredEventRow>>::fail(r3.error());
  const int rc = sqlite3_step(stmt->get());
  if (rc == SQLITE_DONE) return Result<std::optional<StoredEventRow>>::ok(std::nullopt);
  if (rc != SQLITE_ROW) {
    return Result<std::optional<StoredEventRow>>::fail(make_error(
        Status::internal_error, std::string{"读取事件基线失败: "} + sqlite3_errmsg(impl_->db)));
  }
  auto row = read_event_row(stmt->get());
  if (!row) return Result<std::optional<StoredEventRow>>::fail(row.error());
  return Result<std::optional<StoredEventRow>>::ok(std::move(*row));
}

Result<std::vector<StoredOrderRow>> OrderStore::load_order_rows(std::size_t limit) const {
  std::string sql =
      "SELECT o.order_ref, o.client_tag, o.instrument, o.status, o.filled, o.avg_price, "
      "o.priced_qty, o.updated_ts_ns, o.side, o.offset_kind, o.order_qty, o.limit_price_raw, "
      "o.created_ts_ns, r.symbol "
      "FROM orders o LEFT JOIN instrument_refs r "
      "ON r.instrument_id = CAST(o.instrument AS INTEGER) ";
  sql += limit > 0 ? "ORDER BY o.updated_ts_ns DESC LIMIT ?;" : "ORDER BY o.order_ref;";
  auto stmt = Statement::prepare(impl_->db, sql.c_str());
  if (!stmt) return Result<std::vector<StoredOrderRow>>::fail(stmt.error());
  if (limit > 0) {
    auto sized = bind_i64(*stmt, 1, static_cast<std::int64_t>(limit));
    if (!sized) return Result<std::vector<StoredOrderRow>>::fail(sized.error());
  }
  std::vector<StoredOrderRow> rows;
  while (true) {
    const int rc = sqlite3_step(stmt->get());
    if (rc == SQLITE_DONE) break;
    if (rc != SQLITE_ROW) {
      return Result<std::vector<StoredOrderRow>>::fail(make_error(
          Status::internal_error, std::string{"读取快照表失败: "} + sqlite3_errmsg(impl_->db)));
    }
    StoredOrderRow row;
    row.order_ref = sqlite3_column_int64(stmt->get(), 0);
    row.client_tag = column_text(stmt->get(), 1);
    row.instrument = column_text(stmt->get(), 2);
    row.status = sqlite3_column_int(stmt->get(), 3);
    row.filled = sqlite3_column_int64(stmt->get(), 4);
    row.avg_price = sqlite3_column_int64(stmt->get(), 5);
    row.priced_qty = sqlite3_column_int64(stmt->get(), 6);
    row.updated_ts_ns = sqlite3_column_int64(stmt->get(), 7);
    row.side = optional_i64(stmt->get(), 8);
    row.offset = optional_i64(stmt->get(), 9);
    row.qty = optional_i64(stmt->get(), 10);
    row.limit_price_raw = optional_i64(stmt->get(), 11);
    row.created_ts_ns = optional_i64(stmt->get(), 12);
    row.instrument_symbol = optional_text(stmt->get(), 13);
    rows.push_back(std::move(row));
  }
  return Result<std::vector<StoredOrderRow>>::ok(std::move(rows));
}

Result<std::size_t> OrderStore::event_count() const {
  auto stmt = Statement::prepare(impl_->db, "SELECT COUNT(*) FROM order_events;");
  if (!stmt) return Result<std::size_t>::fail(stmt.error());
  if (sqlite3_step(stmt->get()) != SQLITE_ROW) {
    return Result<std::size_t>::fail(
        make_error(Status::internal_error, std::string{"统计事件失败: "} + sqlite3_errmsg(impl_->db)));
  }
  return Result<std::size_t>::ok(static_cast<std::size_t>(sqlite3_column_int64(stmt->get(), 0)));
}

Result<qft::domain::EventSeq> OrderStore::max_event_seq() const {
  auto stmt = Statement::prepare(impl_->db, "SELECT COALESCE(MAX(event_seq), 0) FROM order_events;");
  if (!stmt) return Result<qft::domain::EventSeq>::fail(stmt.error());
  if (sqlite3_step(stmt->get()) != SQLITE_ROW) {
    return Result<qft::domain::EventSeq>::fail(make_error(
        Status::internal_error, std::string{"统计事件水位失败: "} + sqlite3_errmsg(impl_->db)));
  }
  return Result<qft::domain::EventSeq>::ok(
      static_cast<qft::domain::EventSeq>(sqlite3_column_int64(stmt->get(), 0)));
}

Result<void> OrderStore::save_instrument_ref(qft::domain::InstrumentId instrument_id,
                                             std::string_view symbol,
                                             std::string_view exchange) {
  auto stmt = Statement::prepare(
      impl_->db,
      "INSERT INTO instrument_refs(instrument_id, symbol, exchange) VALUES (?, ?, ?) "
      "ON CONFLICT(instrument_id) DO UPDATE SET symbol=excluded.symbol, "
      "exchange=excluded.exchange;");
  if (!stmt) return stmt.error();
  auto r1 = bind_i64(*stmt, 1, static_cast<std::int64_t>(instrument_id));
  auto r2 = bind_text(*stmt, 2, symbol);
  auto r3 = bind_text(*stmt, 3, exchange);
  if (!r1) return r1.error();
  if (!r2) return r2.error();
  if (!r3) return r3.error();
  return done(*stmt);
}

Result<std::vector<OrderEvent>> OrderStore::load_events() const {
  auto rows = load_event_rows();
  if (!rows) return Result<std::vector<OrderEvent>>::fail(rows.error());
  std::vector<OrderEvent> events;
  events.reserve(rows->size());
  for (const StoredEventRow& row : *rows) {
    auto decoded = decode_event_payload(row.payload);
    if (!decoded) return Result<std::vector<OrderEvent>>::fail(decoded.error());
    events.push_back(OrderEvent{static_cast<qft::domain::EventSeq>(row.event_seq),
                                static_cast<OrderId>(row.order_ref),
                                qft::core::Timestamp{std::chrono::nanoseconds{row.ts_ns}},
                                std::move(*decoded)});
  }
  return Result<std::vector<OrderEvent>>::ok(std::move(events));
}

Result<void> OrderStore::save_daily_report(std::string_view trading_day, std::string_view payload) {
  sqlite3* db = impl_->db;
  auto stmt = Statement::prepare(
      db,
      "INSERT INTO daily_reports(trading_day, payload, updated_ts_ns) VALUES (?, ?, ?) "
      "ON CONFLICT(trading_day) DO UPDATE SET payload=excluded.payload, "
      "updated_ts_ns=excluded.updated_ts_ns;");
  if (!stmt) return stmt.error();
  const auto now_ns = std::chrono::duration_cast<std::chrono::nanoseconds>(
                          std::chrono::system_clock::now().time_since_epoch())
                          .count();
  auto r1 = bind_text(*stmt, 1, trading_day);
  auto r2 = bind_text(*stmt, 2, payload);
  auto r3 = bind_i64(*stmt, 3, now_ns);
  if (!r1 || !r2 || !r3) {
    return !r1 ? r1.error() : !r2 ? r2.error() : r3.error();
  }
  if (sqlite3_step(stmt->get()) != SQLITE_DONE) {
    return fail(Status::internal_error,
                std::string{"写入日报失败: "} + sqlite3_errmsg(db));
  }
  return Result<void>::ok();
}

Result<std::size_t> OrderStore::daily_report_count() const {
  auto stmt = Statement::prepare(impl_->db, "SELECT COUNT(*) FROM daily_reports;");
  if (!stmt) return Result<std::size_t>::fail(stmt.error());
  if (sqlite3_step(stmt->get()) != SQLITE_ROW) {
    return Result<std::size_t>::fail(
        make_error(Status::internal_error,
                   std::string{"统计日报失败: "} + sqlite3_errmsg(impl_->db)));
  }
  return Result<std::size_t>::ok(static_cast<std::size_t>(sqlite3_column_int64(stmt->get(), 0)));
}

Result<std::optional<StoredDailyReport>> OrderStore::load_latest_daily_report() const {
  auto stmt = Statement::prepare(
      impl_->db,
      "SELECT trading_day, payload, updated_ts_ns FROM daily_reports "
      "ORDER BY updated_ts_ns DESC, trading_day DESC LIMIT 1;");
  if (!stmt) return Result<std::optional<StoredDailyReport>>::fail(stmt.error());
  const int rc = sqlite3_step(stmt->get());
  if (rc == SQLITE_DONE) return Result<std::optional<StoredDailyReport>>::ok(std::nullopt);
  if (rc != SQLITE_ROW) {
    return Result<std::optional<StoredDailyReport>>::fail(make_error(
        Status::internal_error, std::string{"读取日报失败: "} + sqlite3_errmsg(impl_->db)));
  }
  StoredDailyReport report;
  report.trading_day = column_text(stmt->get(), 0);
  report.payload = column_text(stmt->get(), 1);
  report.updated_ts_ns = sqlite3_column_int64(stmt->get(), 2);
  return Result<std::optional<StoredDailyReport>>::ok(std::move(report));
}

Result<RecoveryResult> recover_orders(const OrderStore& store, const SeedFactory& seed) {
  auto events = store.load_events();
  if (!events) return Result<RecoveryResult>::fail(events.error());
  auto snapshots = store.load_order_rows();
  if (!snapshots) return Result<RecoveryResult>::fail(snapshots.error());

  std::map<OrderId, StoredOrderRow> snapshot_by_ref;
  for (const StoredOrderRow& row : *snapshots) {
    snapshot_by_ref.emplace(static_cast<OrderId>(row.order_ref), row);
  }
  std::map<OrderId, std::vector<OrderEvent>> events_by_ref;
  for (const OrderEvent& ev : *events) events_by_ref[ev.order_id].push_back(ev);

  RecoveryResult result;
  for (const auto& [ref, own_events] : events_by_ref) {
    const auto snapshot_it = snapshot_by_ref.find(ref);
    const std::string client_tag =
        snapshot_it == snapshot_by_ref.end() ? std::string{} : snapshot_it->second.client_tag;
    const std::string instrument =
        snapshot_it == snapshot_by_ref.end() ? std::string{} : snapshot_it->second.instrument;
    auto seeded = seed(ref, client_tag, instrument);
    if (!seeded) {
      ++result.inconsistent_recovery;
      result.problems.push_back(snapshot_problem(ref, "seed", "可构造初始订单", seeded.error().message));
      continue;
    }
    auto replayed = qft::domain::replay_events(std::move(*seeded), own_events);
    if (!replayed) {
      ++result.inconsistent_recovery;
      result.problems.push_back(snapshot_problem(ref, "replay_events", "ok", replayed.error().message));
      continue;
    }
    result.orders.emplace(ref, std::move(*replayed));
  }

  auto report = [&result](OrderId ref, std::string_view field, std::string_view expected,
                          std::string_view actual) {
    ++result.inconsistent_recovery;
    result.problems.push_back(snapshot_problem(ref, field, expected, actual));
  };
  for (const auto& [ref, row] : snapshot_by_ref) {
    const auto it = result.orders.find(ref);
    if (it == result.orders.end()) {
      report(ref, "orders 快照有但无事件", "存在事件", "无事件");
      continue;
    }
    const Order& restored = it->second;
    if (restored.client_id.view() != row.client_tag) {
      report(ref, "client_tag", row.client_tag, restored.client_id.view());
    }
    if (to_dec_string(restored.instrument) != row.instrument) {
      report(ref, "instrument", row.instrument, to_dec_string(restored.instrument));
    }
    if (static_cast<std::int64_t>(restored.status) != row.status) {
      report(ref, "status", std::to_string(row.status), std::to_string(static_cast<int>(restored.status)));
    }
    if (restored.filled.v != row.filled) {
      report(ref, "filled", std::to_string(row.filled), std::to_string(restored.filled.v));
    }
    if (restored.avg_fill_price.raw() != row.avg_price) {
      report(ref, "avg_price", std::to_string(row.avg_price), std::to_string(restored.avg_fill_price.raw()));
    }
    if (restored.priced_qty.v != row.priced_qty) {
      report(ref, "priced_qty", std::to_string(row.priced_qty),
             std::to_string(restored.priced_qty.v));
    }
    const std::int64_t updated_ns = restored.last_update_ts.time_since_epoch().count();
    if (updated_ns != row.updated_ts_ns) {
      report(ref, "updated_ts_ns", std::to_string(row.updated_ts_ns), std::to_string(updated_ns));
    }
    // 新增的 UI 字段在老库里是 NULL，跳过比对；新库写了就必须逐字段一致。
    auto check_meta = [&report, ref, &row](const char* field,
                                           const std::optional<std::int64_t>& stored,
                                           std::int64_t restored_value) {
      if (stored.has_value() && *stored != restored_value) {
        report(ref, field, std::to_string(*stored), std::to_string(restored_value));
      }
    };
    check_meta("side", row.side, static_cast<std::int64_t>(restored.side));
    check_meta("offset", row.offset, static_cast<std::int64_t>(restored.offset));
    check_meta("qty", row.qty, restored.qty.v);
    check_meta("limit_price_raw", row.limit_price_raw, restored.price.v.raw());
    check_meta("created_ts_ns", row.created_ts_ns,
               restored.created_ts.time_since_epoch().count());
  }
  // 反向也要查：事件表多出的订单会凭空回放出一张账本，若快照缺行且无人报错，
  // 等于审计表少写一行也照常启动，后续对账失去参照。
  for (const auto& [ref, restored] : result.orders) {
    (void)restored;
    if (snapshot_by_ref.find(ref) == snapshot_by_ref.end()) {
      report(ref, "orders 快照无但事件有", "存在快照行", "无快照行");
    }
  }
  return Result<RecoveryResult>::ok(std::move(result));
}

}  // namespace qft::storage
