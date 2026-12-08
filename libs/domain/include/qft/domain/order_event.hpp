#pragma once

#include <qft/domain/ids.hpp>
#include <qft/domain/order.hpp>

#include <qft/core/result.hpp>

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <variant>

// 订单事件：事件化是状态机可回放、可幂等的前提（M5 验收 B/C）。
// 每个事件带全局单调 event_seq；同一 seq 重复 apply 不改变状态、不累计成交量、
// 不新增事件行。乱序投递后按 seq 排序重放与在线收敛到同一终态。
namespace qft::domain {

struct SubmitEvent {};   // Created -> PendingSubmit（风控已过）
struct SentEvent {};     // PendingSubmit -> Submitted（已写 socket/柜台）
struct SendFailEvent {
  std::string reason;
};
struct AckEvent {};  // Submitted -> Accepted（未成交确认）
struct AckFillEvent {
  Qty cumulative_qty{0};  // 柜台累计成交量（CTP VolumeTraded），不是增量
  // price<=0 表示"只确认了量、没有权威成交价"：apply_event 只推进 filled，
  // 不更新 avg_fill_price。CTP OnRtnOrder 必须传 0，均价交给 OnRtnTrade。
  Price price{};
  std::int64_t trade_count{0};
};
// 拒单：Created 态为事前风控拒单（reason 来自 risk_gate::Reject），
// Submitted/Unknown 态为柜台拒单。两种都把 reason 落进 Order::reject_reason
// 并随事件入审计表，事后可解释"这笔为什么没发"。
struct RejectEvent {
  std::string reason;
};
struct TimeoutEvent {};  // Submitted/PendingCancel -> Unknown
struct FillEvent {
  Qty cumulative_qty{0};  // 累计成交量：重复回报（同 qty）不会重复加
  Price price{};
  std::string broker_trade_id;  // CTP TradeID，去重键
  std::int64_t trade_count{0};
};
struct CancelEvent {};     // Accepted/PartiallyFilled -> PendingCancel
struct CanceledEvent {};   // PendingCancel -> Canceled
struct ExpireEvent {};     // Accepted/PartiallyFilled -> Expired（收盘/过期）
struct QueryEvent {        // Unknown -> 以柜台为准的终态
  OrderStatus confirmed{OrderStatus::Accepted};
  Qty cumulative_qty{0};
  Price price{};
  std::string reason;
};

using OrderEventData =
    std::variant<SubmitEvent, SentEvent, SendFailEvent, AckEvent, AckFillEvent, RejectEvent,
                 TimeoutEvent, FillEvent, CancelEvent, CanceledEvent, ExpireEvent, QueryEvent>;

struct OrderEvent {
  EventSeq seq{0};      // 全局单调；重放/幂等键
  OrderId order_id{kInvalidOrder};
  Timestamp ts{};       // 事件时间（UTC ns）
  OrderEventData data{};
};

[[nodiscard]] std::string_view event_type_name(const OrderEventData& data) noexcept;

// 纯迁移函数：不修改 order，只回答"该事件在当前状态下是否合法"。
// nullopt = 非法迁移（不是错误码）；有值 = 合法的目标状态候选。
// 5003 invalid_transition 由 apply_event / replay_events 在真的违反不变量时返回，
// 不要再把错误码语义写进本函数。
//
// 注意契约：成交类事件一律返回 PartiallyFilled 作为候选，**精确终态
// （Filled / PartiallyFilled）只由 apply_event 依据累计成交量判定**。
// 调用方（尤其 trade_ctp 适配器）不得把这里的返回值当作订单最终状态；
// 需要"下一状态"的判定请用 apply_event 之后的 order.status。
[[nodiscard]] std::optional<OrderStatus> transition(OrderStatus current,
                                                    const OrderEventData& data) noexcept;

// 外部命令（撤单）在各订单状态下的动作。
//
// 这张表是"命令 × 状态"的机器判据：调用方不再自己写 if 判断该不该撤。
// 手写的分支一多就一定会漏格子——"已成交的单又被发撤单"就是这么来的：
// 领域层会判"非法状态迁移 Filled --cancel--> ?"，整轮运行被判失败。
// 状态机是唯一权威，命令语义就长在状态机旁边。
enum class CancelAction {
  Skip,  // 不该发撤单：已终态 / 尚未报单 / 撤单已在途。幂等 no-op。
  Send,  // 现在就发撤单。
  Wait,  // 还没到可撤状态：等回报或等查询确认后再决定。
};
[[nodiscard]] CancelAction cancel_action_for(OrderStatus status) noexcept;
[[nodiscard]] std::string_view cancel_action_name(CancelAction action) noexcept;

// 应用事件：合法则就地更新 order（成交量/均价/时间戳/状态），记录 seq；
// 重复 seq（已存在）直接返回 ok 且不改动。
// 违反不变量（如累计成交量倒退、非法命令）返回 5003，order 保持原样。
// 例外：Rejected 后迟到的 Fill/AckFill（脏成交）计 order.inconsistent_late_fill；
// QueryEvent 是查询确认，只记 seq 并忽略、不计数。两者都返回 ok，
// 不在 trade_ctp 捕获错误码降级。
[[nodiscard]] qft::core::Result<void> apply_event(Order& order, const OrderEvent& event);

// 按 event_seq 顺序重放一批事件到指定订单，返回最终订单。
// 重复 seq 自动跳过；输入无需已排序（内部按 seq 稳定排序）。
[[nodiscard]] qft::core::Result<Order> replay_events(Order seed,
                                                     std::vector<OrderEvent> events);

}  // namespace qft::domain
