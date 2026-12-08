#pragma once

#include <qft/domain/ids.hpp>
#include <qft/domain/order.hpp>
#include <qft/domain/order_event.hpp>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

// 固定种子的 400 笔剧本：失败可复现是 A/B/C 验收的前提。
// 剧本只描述"何时、以什么参数下什么单"和一条价格路径，撮合规则在 matching_engine。
namespace qft::simtrade {

// 显式引入领域类型：simtrade 不复制一套强类型，也不靠全局 using 污染。
using qft::domain::AckEvent;
using qft::domain::AckFillEvent;
using qft::domain::CanceledEvent;
using qft::domain::CancelEvent;
using qft::domain::ClientOrderId;
using qft::domain::Decimal;
using qft::domain::event_type_name;
using qft::domain::EventSeq;
using qft::domain::ExpireEvent;
using qft::domain::FillEvent;
using qft::domain::InstrumentId;
using qft::domain::kInvalidOrder;
using qft::domain::Offset;
using qft::domain::Order;
using qft::domain::OrderEvent;
using qft::domain::OrderEventData;
using qft::domain::OrderId;
using qft::domain::order_status_name;
using qft::domain::OrderStatus;
using qft::domain::OrderType;
using qft::domain::Price;
using qft::domain::Qty;
using qft::domain::RejectEvent;
using qft::domain::SentEvent;
using qft::domain::Side;
using qft::domain::SubmitEvent;
using qft::domain::Timestamp;

enum class ScenarioKind : std::uint8_t {
  FullFill,            // 市价/限价全成
  Reject,              // 拒单
  RejectWithLateFill,  // 拒单后柜台补推一笔成交（脏数据，domain 计数忽略）
  CancelOnly,          // 未成交即撤
  PartialThenCancel,   // 部分成交后撤单
  PartialThenFull,     // 部分成交后继续成交至全成
  Expire,              // 收盘仍挂单，过期终态
};

[[nodiscard]] std::string_view scenario_kind_name(ScenarioKind kind) noexcept;

struct Tick {
  Timestamp ts{};
  Price last{};
};

struct OrderRequest {
  ScenarioKind kind{ScenarioKind::FullFill};
  InstrumentId instrument{1};
  Side side{Side::Buy};
  Offset offset{Offset::Open};
  OrderType type{OrderType::Limit};
  Qty qty{1};
  Price limit{};
  std::size_t submit_tick{0};
  std::string client_tag{};  // ClientOrderId.bytes
  std::string reject_reason{};
};

struct Scenario {
  std::uint32_t seed{0};
  std::vector<Tick> ticks{};
  std::vector<OrderRequest> requests{};  // 按 submit_tick 非降序
};

struct ScenarioConfig {
  std::uint32_t seed{20261207};
  std::size_t order_count{400};
  std::size_t tick_count{160};
};

// 同一个 seed 必定产出逐字段相同的剧本（单测用 fingerprint 锁住）。
[[nodiscard]] Scenario make_scenario(const ScenarioConfig& cfg = {});

// FNV-1a：把种子、价格路径与全部订单参数压成一个可比较的指纹。
[[nodiscard]] std::uint64_t scenario_fingerprint(const Scenario& scenario);

}  // namespace qft::simtrade
