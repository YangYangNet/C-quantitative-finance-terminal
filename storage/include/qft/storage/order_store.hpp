#pragma once

#include <qft/core/result.hpp>
#include <qft/domain/order.hpp>
#include <qft/domain/order_event.hpp>

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// 订单审计表：orders 快照 + order_events 事件日志（SQLite/WAL）。
// 属于 qft_storage；qft_simtrade 不依赖它，存储是 simtrade 的消费者。
// 表结构与恢复语义见 docs/subsystems/simtrade.md §4。
namespace qft::storage {

using qft::domain::Order;
using qft::domain::OrderEvent;
using qft::domain::OrderEventData;
using qft::domain::OrderId;

// orders 表的原始行快照：只存恢复所需的字段，
// 其余领域字段由调用方在 SeedFactory 里提供（剧本 / 在途订单重绑定）。
struct StoredOrderRow {
  std::int64_t order_ref{0};
  std::string client_tag;
  std::string instrument;
  std::int32_t status{0};
  std::int64_t filled{0};
  std::int64_t avg_price{0};
  // 已定价成交量也参与恢复比对：重放必须和快照一致，否则重启后会用错误的
  // 定价进度给后到的成交补价。单调量，不从 filled 反推。
  std::int64_t priced_qty{0};
  std::int64_t updated_ts_ns{0};
  // UI 对账所需的可选字段：老库没有这些列，读出来是 nullopt，界面必须显示
  // “未记录”，不能用默认值伪造方向/开平/价格。新库由 write_batch 逐笔写入。
  std::optional<std::int64_t> side;
  std::optional<std::int64_t> offset;
  std::optional<std::int64_t> qty;
  std::optional<std::int64_t> limit_price_raw;
  std::optional<std::int64_t> created_ts_ns;
};

struct StoredDailyReport {
  std::string trading_day;
  std::string payload;
  std::int64_t updated_ts_ns{0};
};

struct StoredEventRow {
  std::int64_t event_seq{0};
  std::int64_t order_ref{0};
  std::string event_type;
  std::vector<std::uint8_t> payload;
  std::int64_t ts_ns{0};
};

// OrderEventData 的二进制编码：事件类型 1 字节 + 定长小端整数字段 +
// uint32 长度前缀的字符串。用于 payload BLOB；解码失败返回错误，不静默跳过。
[[nodiscard]] qft::core::Result<std::vector<std::uint8_t>> encode_event_payload(
    const OrderEventData& data);
[[nodiscard]] qft::core::Result<OrderEventData> decode_event_payload(
    const std::vector<std::uint8_t>& payload);

class OrderStore {
 public:
  ~OrderStore();
  OrderStore(OrderStore&&) noexcept;
  OrderStore& operator=(OrderStore&&) noexcept;
  OrderStore(const OrderStore&) = delete;
  OrderStore& operator=(const OrderStore&) = delete;

  // 打开（不存在则创建）数据库、建表并启用 WAL + synchronous=NORMAL。
  [[nodiscard]] static qft::core::Result<OrderStore> open(const std::filesystem::path& path);

  // 一批事件 + 订单快照在单个事务里提交；event_seq 冲突 INSERT OR IGNORE。
  [[nodiscard]] qft::core::Result<void> write_batch(const std::vector<OrderEvent>& events,
                                                    const std::vector<Order>& orders);

  // 原始行（含 payload），供幂等/行数断言；事件按 event_seq 升序。
  [[nodiscard]] qft::core::Result<std::vector<StoredEventRow>> load_event_rows() const;
  [[nodiscard]] qft::core::Result<std::vector<StoredOrderRow>> load_order_rows() const;
  [[nodiscard]] qft::core::Result<std::size_t> event_count() const;

  // 解码后的事件，按 event_seq 升序；解码失败直接返回错误。
  [[nodiscard]] qft::core::Result<std::vector<OrderEvent>> load_events() const;

  // 交易日日报落库：同一 trading_day 覆盖写。
  // payload 是日报 JSON（与 metrics.json 同构的字段），storage 不解析它的内容——
  // 和 order_events 存 payload 是同一个模式：结构归业务层，这里只负责留存。
  [[nodiscard]] qft::core::Result<void> save_daily_report(std::string_view trading_day,
                                                           std::string_view payload);
  [[nodiscard]] qft::core::Result<std::size_t> daily_report_count() const;
  // 最近一次写入的日报（按 updated_ts_ns 取最新）。storage 不解析 payload，
  // 结构由 trade_ctp 定义；UI 用它展示柜台持仓快照与交易日。
  [[nodiscard]] qft::core::Result<std::optional<StoredDailyReport>> load_latest_daily_report() const;

 private:
  struct Impl;
  explicit OrderStore(std::unique_ptr<Impl> impl);
  std::unique_ptr<Impl> impl_;
};

// 恢复时种子订单由调用方提供：orders 表没有 side/type/qty/limit 这些字段，
// 测试从剧本项目取，实盘从在途订单的柜台回报重绑定。
using SeedFactory = std::function<qft::core::Result<Order>(
    OrderId order_ref, std::string_view client_tag, std::string_view instrument)>;

struct RecoveryResult {
  std::map<OrderId, Order> orders{};
  std::size_t inconsistent_recovery{0};
  std::vector<std::string> problems{};

  // 任一不符即为带病恢复：调用方必须拒绝启动，不静默运行。
  [[nodiscard]] bool ok() const noexcept {
    return inconsistent_recovery == 0 && problems.empty();
  }
};

// 空 OMS 恢复：按 event_seq 重放 -> 与 orders 快照逐字段比对。
// 不一致累计到 inconsistent_recovery，不抛异常、不静默跳过。
[[nodiscard]] qft::core::Result<RecoveryResult> recover_orders(const OrderStore& store,
                                                               const SeedFactory& seed);

}  // namespace qft::storage
