#include "ui/widgets/audit_models.hpp"

#include <qft/domain/order.hpp>
#include <qft/storage/order_store.hpp>

#include <gtest/gtest.h>

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <system_error>

namespace {

struct TempAuditDb {
  std::filesystem::path path;

  TempAuditDb()
      : path(std::filesystem::temp_directory_path() /
             ("qft_audit_models_" +
              std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + ".db")) {}

  ~TempAuditDb() {
    std::error_code ec;
    std::filesystem::remove(path, ec);
    std::filesystem::remove(std::string{path.string()} + "-wal", ec);
    std::filesystem::remove(std::string{path.string()} + "-shm", ec);
  }
};

using qft::domain::ClientOrderId;
using qft::domain::Decimal;
using qft::domain::FillEvent;
using qft::domain::InstrumentId;
using qft::domain::Offset;
using qft::domain::Order;
using qft::domain::OrderEvent;
using qft::domain::OrderId;
using qft::domain::OrderStatus;
using qft::domain::Price;
using qft::domain::Qty;
using qft::domain::Side;
using qft::domain::Timestamp;
using qft::storage::OrderStore;

}  // namespace

TEST(AuditModels, SignatureTracksNewestStatusChangeWithSameRowCount) {
  qft::ui::OrderViewRow older;
  older.ts_ns = 100;
  older.status = OrderStatus::Submitted;
  older.status_text = QStringLiteral("已发送");
  qft::ui::OrderViewRow newer = older;
  newer.ts_ns = 200;
  newer.status = OrderStatus::Accepted;
  newer.status_text = QStringLiteral("已报");

  qft::ui::AuditSnapshot before;
  before.orders.push_back(newer);
  before.orders.push_back(older);
  qft::ui::AuditSnapshot after = before;
  after.orders.front().status = OrderStatus::Filled;
  after.orders.front().status_text = QStringLiteral("已成");

  EXPECT_EQ(before.orders.size(), after.orders.size());
  EXPECT_NE(qft::ui::auditSnapshotSignature(before), qft::ui::auditSnapshotSignature(after))
      << "行数不变、最新一行状态变化时签名也必须变";
}

TEST(AuditModels, IncrementalSkipsWhenWatermarkUnchanged) {
  TempAuditDb db;
  {
    auto opened = OrderStore::open(db.path);
    ASSERT_TRUE(opened.has_value()) << opened.error().message;
    OrderStore store = std::move(*opened);
    const Timestamp ts{std::chrono::nanoseconds{1700000000000000000LL}};
    auto written = store.write_batch({OrderEvent{1, 1, ts, qft::domain::AckEvent{}}}, {});
    ASSERT_TRUE(written.has_value()) << written.error().message;
  }

  const auto first = qft::ui::loadAuditSnapshotIfChanged(db.path, {});
  EXPECT_TRUE(first.changed);
  EXPECT_EQ(first.watermark.event_seq, 1U);
  const auto unchanged = qft::ui::loadAuditSnapshotIfChanged(db.path, first.watermark);
  EXPECT_FALSE(unchanged.changed) << "水位没动不该重新构造快照";

  {
    auto opened = OrderStore::open(db.path);
    ASSERT_TRUE(opened.has_value()) << opened.error().message;
    OrderStore store = std::move(*opened);
    const Timestamp ts{std::chrono::nanoseconds{1700000001000000000LL}};
    auto written = store.write_batch({OrderEvent{2, 1, ts, qft::domain::AckEvent{}}}, {});
    ASSERT_TRUE(written.has_value()) << written.error().message;
  }
  const auto advanced = qft::ui::loadAuditSnapshotIfChanged(db.path, first.watermark);
  EXPECT_TRUE(advanced.changed);
  EXPECT_EQ(advanced.watermark.event_seq, 2U);
}

TEST(AuditModels, LoadsReadableSymbolChineseStatusAndSideTone) {
  TempAuditDb db;
  auto opened = OrderStore::open(db.path);
  ASSERT_TRUE(opened.has_value()) << opened.error().message;
  OrderStore store = std::move(*opened);

  const Timestamp ts{std::chrono::nanoseconds{1700000000000000000LL}};
  Order order = qft::domain::make_order(OrderId{1}, ClientOrderId{"audit-ui"}, InstrumentId{7},
                                        Side::Buy, Offset::Open, qft::domain::OrderType::Limit,
                                        Qty{2}, Price{Decimal::from_raw(3500 * Decimal::kScale)},
                                        ts);
  order.status = OrderStatus::Filled;
  order.filled.v = 2;
  order.last_update_ts = ts;
  const OrderEvent fill{1, order.id, ts,
                        FillEvent{Qty{2}, Price{Decimal::from_raw(3510 * Decimal::kScale)},
                                  "trade-ui", 1}};
  auto written = store.write_batch({fill}, {order});
  ASSERT_TRUE(written.has_value()) << written.error().message;
  auto ref_saved = store.save_instrument_ref(order.instrument, "rb2610", "SHFE");
  ASSERT_TRUE(ref_saved.has_value()) << ref_saved.error().message;

  const auto snapshot = qft::ui::loadAuditSnapshot(db.path);
  ASSERT_EQ(snapshot.orders.size(), 1U);
  const auto& row = snapshot.orders.front();
  EXPECT_EQ(row.instrument, QStringLiteral("rb2610"));
  EXPECT_EQ(row.status_text, QStringLiteral("已成"));
  EXPECT_EQ(row.side, QStringLiteral("买"));
  EXPECT_EQ(row.side_tone, qft::ui::AuditTone::Up);
  EXPECT_EQ(row.time.length(), 8);  // HH:mm:ss，不带毫秒
  ASSERT_EQ(snapshot.trades.size(), 1U);
  EXPECT_EQ(snapshot.trades.front().instrument, QStringLiteral("rb2610"));
  EXPECT_EQ(snapshot.trades.front().side_tone, qft::ui::AuditTone::Up);
}
