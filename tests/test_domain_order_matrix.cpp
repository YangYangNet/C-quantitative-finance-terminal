// 订单状态机的穷举矩阵：11 个状态 × 12 种事件 = 132 格，每格都有明确判据。
//
// 为什么要有这个文件：手写用例天然从"下单 → 部分成交 → 撤单"这条主路径出发，
// 而状态机最容易长错的地方恰恰是没人主动去点的格子（例如 Filled × Cancel）。
// 这里把"状态 × 事件"的静态空间一次穷举完，把判据交给机器，而不是交给
// 某个人的抽样阅读。
//
// golden 表的来源：docs/architecture/domain-model.md §6.1 的状态机与迁移表。
// 表里额外收录了三类"CTP 现实"，都写在这里而不是藏在实现的 if 里：
//   1. Submitted --fill-->：成交回报可能先于报单回报到达；
//   2. Accepted/PartiallyFilled/PendingCancel --ack_fill-->：OnRtnOrder 的
//      累计成交量回报会在受理之后继续推送；
//   3. Unknown --reject/canceled-->：本地超时进 Unknown 之后，柜台的拒单
//      或撤单成功回报仍可能晚到。
// 凡是文档与实现不一致的地方，要么改实现、要么改文档，不留"实现说了算"。
#include <qft/core/decimal.hpp>
#include <qft/core/guard.hpp>
#include <qft/domain/order.hpp>
#include <qft/domain/order_event.hpp>

#include <gtest/gtest.h>

#include <array>
#include <cstdint>
#include <optional>
#include <random>
#include <string>
#include <utility>
#include <vector>

namespace {

using namespace qft::domain;
using qft::core::Status;

constexpr std::int64_t kScale = Decimal::kScale;
constexpr std::int64_t kPriceRaw = 3'500'000'000LL;  // 3500.00000000

// 事件全集：与 OrderEventData 的 12 个变体一一对应。
enum class Ev {
  Submit,
  Sent,
  SendFail,
  Ack,
  AckFill,
  Reject,
  Timeout,
  Fill,
  Cancel,
  Canceled,
  Expire,
  Query,
  Count
};

constexpr std::size_t kEvCount = static_cast<std::size_t>(Ev::Count);

const std::array<Ev, kEvCount> kAllEvents = {
    Ev::Submit, Ev::Sent,      Ev::SendFail, Ev::Ack,  Ev::AckFill, Ev::Reject,
    Ev::Timeout, Ev::Fill,     Ev::Cancel,   Ev::Canceled, Ev::Expire, Ev::Query};

const std::array<const char*, kEvCount> kEventNames = {
    "submit", "sent", "send_fail", "ack",  "ack_fill", "reject",
    "timeout", "fill", "cancel",   "canceled", "expire", "query"};

// 状态全集：与 OrderStatus 的 11 个值一一对应。
enum class St {
  Created,
  PendingSubmit,
  Submitted,
  Accepted,
  PartiallyFilled,
  PendingCancel,
  Unknown,
  Filled,
  Canceled,
  Rejected,
  Expired,
  Count
};

constexpr std::size_t kStCount = static_cast<std::size_t>(St::Count);

const std::array<St, kStCount> kAllStates = {
    St::Created,     St::PendingSubmit, St::Submitted,   St::Accepted, St::PartiallyFilled,
    St::PendingCancel, St::Unknown,     St::Filled,      St::Canceled, St::Rejected,
    St::Expired};

const std::array<const char*, kStCount> kStateNames = {
    "Created",     "PendingSubmit", "Submitted",   "Accepted", "PartiallyFilled",
    "PendingCancel", "Unknown",     "Filled",      "Canceled", "Rejected",
    "Expired"};

// golden 表：每行 12 个字符，位置对应事件顺序；字符是目标状态的编码，
// '-' 表示非法迁移（transition 必须返回 nullopt）。
//
// 编码不能用状态名首字母：PendingSubmit / PartiallyFilled / PendingCancel
// 都以 P 开头，Created / Canceled 都以 C 开头，会撞车。所以用独立字母：
//   p=PendingSubmit s=Submitted a=Accepted f=PartiallyFilled x=PendingCancel
//   u=Unknown l=Filled k=Canceled r=Rejected e=Expired c=Created
const std::array<const char*, kStCount> kGolden = {
    /* Created         */ "p----r------",
    /* PendingSubmit   */ "-sr---------",
    /* Submitted       */ "---afruf----",
    /* Accepted        */ "----f--fx-e-",
    /* PartiallyFilled */ "----f--fx-e-",
    /* PendingCancel   */ "----f-uf-k--",
    /* Unknown         */ "-----r---k-a",
    /* Filled          */ "------------",
    /* Canceled        */ "------------",
    /* Rejected        */ "------------",
    /* Expired         */ "------------"};

OrderStatus status_of(St s) {
  switch (s) {
    case St::Created: return OrderStatus::Created;
    case St::PendingSubmit: return OrderStatus::PendingSubmit;
    case St::Submitted: return OrderStatus::Submitted;
    case St::Accepted: return OrderStatus::Accepted;
    case St::PartiallyFilled: return OrderStatus::PartiallyFilled;
    case St::PendingCancel: return OrderStatus::PendingCancel;
    case St::Unknown: return OrderStatus::Unknown;
    case St::Filled: return OrderStatus::Filled;
    case St::Canceled: return OrderStatus::Canceled;
    case St::Rejected: return OrderStatus::Rejected;
    case St::Expired: return OrderStatus::Expired;
    case St::Count: break;
  }
  return OrderStatus::Created;
}

char golden_char(St from, Ev ev) {
  return kGolden[static_cast<std::size_t>(from)][static_cast<std::size_t>(ev)];
}

// golden 表用独立字母编码目标状态，这里反解回 OrderStatus。
// 未知字母返回 Created —— 但那意味着 golden 表写错了，测试必须失败而不是
// 悄悄通过，所以调用方要同时检查 golden_char 是否为 '-'。
OrderStatus golden_target(char cell) {
  switch (cell) {
    case 'c': return OrderStatus::Created;
    case 'p': return OrderStatus::PendingSubmit;
    case 's': return OrderStatus::Submitted;
    case 'a': return OrderStatus::Accepted;
    case 'f': return OrderStatus::PartiallyFilled;
    case 'x': return OrderStatus::PendingCancel;
    case 'u': return OrderStatus::Unknown;
    case 'l': return OrderStatus::Filled;
    case 'k': return OrderStatus::Canceled;
    case 'r': return OrderStatus::Rejected;
    case 'e': return OrderStatus::Expired;
    default: return OrderStatus::Created;
  }
}

// golden 字母是否是合法的状态编码（表自检用）。
bool is_golden_code(char cell) {
  switch (cell) {
    case 'c': case 'p': case 's': case 'a': case 'f': case 'x':
    case 'u': case 'l': case 'k': case 'r': case 'e':
      return true;
    default:
      return false;
  }
}

OrderEventData make_event(Ev ev) {
  switch (ev) {
    case Ev::Submit: return SubmitEvent{};
    case Ev::Sent: return SentEvent{};
    case Ev::SendFail: return SendFailEvent{"发送失败"};
    case Ev::Ack: return AckEvent{};
    case Ev::AckFill: return AckFillEvent{Qty{1}, Price{Decimal::from_raw(kPriceRaw)}, 1};
    case Ev::Reject: return RejectEvent{"柜台拒单"};
    case Ev::Timeout: return TimeoutEvent{};
    case Ev::Fill:
      return FillEvent{Qty{1}, Price{Decimal::from_raw(kPriceRaw)}, "trade-1", 1};
    case Ev::Cancel: return CancelEvent{};
    case Ev::Canceled: return CanceledEvent{};
    case Ev::Expire: return ExpireEvent{};
    case Ev::Query:
      return QueryEvent{OrderStatus::Accepted, Qty{0}, Price{}, "查询确认"};
    case Ev::Count: break;
  }
  return SubmitEvent{};
}

Order make_order(Qty qty) {
  return qft::domain::make_order(1, ClientOrderId{"ma-20261207-0001"}, 7, Side::Buy,
                                 Offset::Open, OrderType::Limit, qty,
                                 Price{Decimal::from_raw(kPriceRaw)},
                                 Timestamp{std::chrono::seconds{1'700'000'000}});
}

OrderEvent wrap(OrderEventData data, EventSeq seq) {
  return OrderEvent{seq, 1, Timestamp{std::chrono::seconds{1'700'000'000 + seq}},
                    std::move(data)};
}

// 把订单放到指定状态：走一条合法的路径，而不是直接改 status 字段。
// 直接改 status 会绕过状态机，测试就测不到"这条路真的走得到"。
Order order_in_state(St target, Qty qty = Qty{10}) {
  Order o = make_order(qty);
  EventSeq seq = 1;
  auto step = [&](OrderEventData data) {
    auto applied = apply_event(o, wrap(std::move(data), seq++));
    EXPECT_TRUE(applied.has_value()) << applied.error().message;
  };
  switch (target) {
    case St::Created:
      break;
    case St::PendingSubmit:
      step(SubmitEvent{});
      break;
    case St::Submitted:
      step(SubmitEvent{});
      step(SentEvent{});
      break;
    case St::Accepted:
      step(SubmitEvent{});
      step(SentEvent{});
      step(AckEvent{});
      break;
    case St::PartiallyFilled:
      step(SubmitEvent{});
      step(SentEvent{});
      step(AckEvent{});
      step(FillEvent{Qty{1}, Price{Decimal::from_raw(kPriceRaw)}, "t1", 1});
      break;
    case St::PendingCancel:
      step(SubmitEvent{});
      step(SentEvent{});
      step(AckEvent{});
      step(CancelEvent{});
      break;
    case St::Unknown:
      step(SubmitEvent{});
      step(SentEvent{});
      step(TimeoutEvent{});
      break;
    case St::Filled:
      step(SubmitEvent{});
      step(SentEvent{});
      step(AckEvent{});
      step(FillEvent{Qty{qty.v}, Price{Decimal::from_raw(kPriceRaw)}, "t1", 1});
      break;
    case St::Canceled:
      step(SubmitEvent{});
      step(SentEvent{});
      step(AckEvent{});
      step(CancelEvent{});
      step(CanceledEvent{});
      break;
    case St::Rejected:
      step(SubmitEvent{});
      step(SentEvent{});
      step(RejectEvent{"柜台拒单"});
      break;
    case St::Expired:
      step(SubmitEvent{});
      step(SentEvent{});
      step(AckEvent{});
      step(ExpireEvent{});
      break;
    case St::Count:
      break;
  }
  EXPECT_EQ(o.status, status_of(target));
  return o;
}

// 订单快照：用来断言"非法迁移后订单保持原样"。
struct Snapshot {
  OrderStatus status;
  Qty filled;
  Qty priced;
  Decimal avg;
  std::string reject_reason;
  std::size_t seqs;
  bool operator==(const Snapshot& other) const {
    return status == other.status && filled == other.filled && priced == other.priced &&
           avg == other.avg && reject_reason == other.reject_reason && seqs == other.seqs;
  }
};

Snapshot snapshot_of(const Order& o) {
  return Snapshot{o.status, o.filled, o.priced_qty, o.avg_fill_price, o.reject_reason,
                  o.applied_seqs.size()};
}

// ---------------------------------------------------------------------------
// 0) golden 表自身必须先是对的：长度、字母合法性、状态/事件全集一致。
//    手写的表也会写错（本文件第一版就有一行少了一个 '-'），表错了会把实现
//    "改对成错"，所以表本身也要有机器判据。
// ---------------------------------------------------------------------------

TEST(DomainOrderMatrix, GoldenTableIsWellFormed) {
  for (const St from : kAllStates) {
    const std::string row = kGolden[static_cast<std::size_t>(from)];
    EXPECT_EQ(row.size(), kEvCount)
        << kStateNames[static_cast<std::size_t>(from)] << " 行长度必须等于事件数";
    for (const Ev ev : kAllEvents) {
      const char cell = golden_char(from, ev);
      if (cell == '-') continue;
      // 每个非 '-' 字母都必须是合法的状态编码，否则这一格是无效编码。
      EXPECT_TRUE(is_golden_code(cell))
          << kStateNames[static_cast<std::size_t>(from)] << " x "
          << kEventNames[static_cast<std::size_t>(ev)] << ": 无法识别的 golden 字母";
    }
  }
  // 状态全集与事件全集的规模写死在表里，漏了状态就会静默少测格子。
  EXPECT_EQ(kStCount, 11U) << "OrderStatus 的取值数变了，golden 表要同步";
  EXPECT_EQ(kEvCount, 12U) << "OrderEventData 的变体数变了，golden 表要同步";
}

// ---------------------------------------------------------------------------
// 1) transition 的静态矩阵：132 格，每格判据 = 有值时目标状态精确匹配。
// ---------------------------------------------------------------------------

TEST(DomainOrderMatrix, TransitionMatchesGoldenTableForEveryCell) {
  for (const St from : kAllStates) {
    for (const Ev ev : kAllEvents) {
      const char cell = golden_char(from, ev);
      const auto got = transition(status_of(from), make_event(ev));
      const std::string where =
          std::string(kStateNames[static_cast<std::size_t>(from)]) + " x " +
          kEventNames[static_cast<std::size_t>(ev)];
      if (cell == '-') {
        EXPECT_FALSE(got.has_value()) << where << ": 非法格子必须返回 nullopt";
      } else {
        ASSERT_TRUE(got.has_value()) << where << ": 合法格子必须有目标状态";
        EXPECT_EQ(*got, golden_target(cell)) << where << ": 目标状态与 golden 表不符";
      }
    }
  }
}

// ---------------------------------------------------------------------------
// 2) apply_event 的矩阵：合法格子推进状态，非法格子必须报错且订单不变。
//    终态另有一组特殊规则：迟到的成交/查询被容忍（只更新统计、不改状态），
//    其余命令（submit/sent/ack/reject/timeout/cancel/canceled/expire）必须报错。
// ---------------------------------------------------------------------------

TEST(DomainOrderMatrix, ApplyEventMatchesGoldenTableForEveryCell) {
  for (const St from : kAllStates) {
    for (const Ev ev : kAllEvents) {
      const bool terminal = is_terminal(status_of(from));
      const bool late_report =
          ev == Ev::Fill || ev == Ev::AckFill || ev == Ev::Query;
      const char cell = golden_char(from, ev);
      Order o = order_in_state(from);
      const Snapshot before = snapshot_of(o);
      const auto applied = apply_event(o, wrap(make_event(ev), 100));
      const std::string where =
          std::string(kStateNames[static_cast<std::size_t>(from)]) + " x " +
          kEventNames[static_cast<std::size_t>(ev)];

      if (cell != '-' && !terminal) {
        ASSERT_TRUE(applied.has_value()) << where << ": 合法格子不应报错";
        // 成交类事件的精确终态由累计量决定：1 手 < 委托量 => PartiallyFilled。
        if (ev == Ev::Fill || ev == Ev::AckFill) {
          EXPECT_EQ(o.status, OrderStatus::PartiallyFilled) << where;
        } else {
          EXPECT_EQ(o.status, golden_target(cell)) << where;
        }
        EXPECT_GT(o.applied_seqs.size(), before.seqs) << where << ": 合法事件必须记 seq";
      } else if (terminal && late_report) {
        // 终态下的迟到回报：容忍，不改状态。
        ASSERT_TRUE(applied.has_value()) << where << ": 终态迟到回报必须被容忍";
        EXPECT_EQ(o.status, before.status) << where << ": 终态不允许再迁移";
        if (from == St::Rejected && (ev == Ev::Fill || ev == Ev::AckFill)) {
          EXPECT_EQ(o.inconsistent_late_fill, 1U) << where << ": 拒单后的迟到成交必须计数";
          EXPECT_EQ(o.filled.v, before.filled.v) << where << ": 脏成交不得计入成交量";
        }
        if (from == St::Rejected && ev == Ev::Query) {
          EXPECT_EQ(o.inconsistent_late_fill, 0U) << where << ": 查询确认不是脏成交";
        }
      } else {
        ASSERT_FALSE(applied.has_value()) << where << ": 非法格子必须报错";
        EXPECT_EQ(applied.error().code, Status::invalid_transition) << where;
        // 原因必须落进错误信息：状态名 + 事件名，事后才解释得清"这笔为什么没发"。
        EXPECT_NE(applied.error().message.find(kStateNames[static_cast<std::size_t>(from)]),
                  std::string::npos)
            << where << ": 错误信息必须含当前状态";
        EXPECT_NE(applied.error().message.find(kEventNames[static_cast<std::size_t>(ev)]),
                  std::string::npos)
            << where << ": 错误信息必须含事件名";
        EXPECT_TRUE(snapshot_of(o) == before) << where << ": 非法迁移后订单必须保持原样";
      }
    }
  }
}

// ---------------------------------------------------------------------------
// 3) 查询确认：柜台的 OrderStatus 是权威，但不能把订单确认成"更早"的状态。
//    Unknown --query--> Created 这种回退会让后续 submit 重新合法，等于让
//    已经发出去的订单再发一次。
// ---------------------------------------------------------------------------

TEST(DomainOrderMatrix, QueryConfirmationCannotRegressToEarlierState) {
  const std::array<OrderStatus, 6> allowed{
      OrderStatus::Unknown, OrderStatus::Accepted, OrderStatus::PartiallyFilled,
      OrderStatus::Filled, OrderStatus::Canceled, OrderStatus::Rejected};
  for (const OrderStatus confirmed : allowed) {
    const auto got = transition(OrderStatus::Unknown,
                                 QueryEvent{confirmed, Qty{0}, Price{}, "查询确认"});
    ASSERT_TRUE(got.has_value()) << "查询确认 " << order_status_name(confirmed) << " 应被接受";
    EXPECT_EQ(*got, confirmed);
  }

  const std::array<OrderStatus, 4> rejected{OrderStatus::Created, OrderStatus::PendingSubmit,
                                            OrderStatus::Submitted, OrderStatus::PendingCancel};
  for (const OrderStatus confirmed : rejected) {
    EXPECT_FALSE(transition(OrderStatus::Unknown,
                             QueryEvent{confirmed, Qty{0}, Price{}, "查询确认"})
                     .has_value())
        << "查询确认不能把订单退回 " << order_status_name(confirmed);
  }
}

// 查询确认"仍在挂单但未成交"时，状态必须是 Accepted。
// 若按累计量一刀切成 PartiallyFilled，本地就会凭空多出 0 手成交的"部分成交"。
TEST(DomainOrderMatrix, QueryConfirmingStillWorkingKeepsAccepted) {
  Order o = order_in_state(St::Unknown);
  const auto applied = apply_event(
      o, wrap(QueryEvent{OrderStatus::Accepted, Qty{0}, Price{}, "查询确认"}, 200));
  ASSERT_TRUE(applied.has_value()) << applied.error().message;
  EXPECT_EQ(o.status, OrderStatus::Accepted);
  EXPECT_EQ(o.filled.v, 0);
}

// ---------------------------------------------------------------------------
// 5) 命令 × 状态矩阵：撤单命令在每个状态下该做什么。
//    这是 CLI 层那条用户故事（"--cancel-after 在终态时必须是幂等 no-op 且退出 0"）
//    的机器判据。判定只有一处来源：domain 的 cancel_action_for。
// ---------------------------------------------------------------------------

TEST(DomainOrderMatrix, CancelActionIsDefinedForEveryState) {
  // 每个状态都必须有明确动作，不允许"未定义"落到默认分支。
  const std::array<std::pair<OrderStatus, CancelAction>, kStCount> expected{
      std::pair{OrderStatus::Created, CancelAction::Skip},
      std::pair{OrderStatus::PendingSubmit, CancelAction::Wait},
      std::pair{OrderStatus::Submitted, CancelAction::Wait},
      std::pair{OrderStatus::Accepted, CancelAction::Send},
      std::pair{OrderStatus::PartiallyFilled, CancelAction::Send},
      std::pair{OrderStatus::PendingCancel, CancelAction::Skip},
      std::pair{OrderStatus::Unknown, CancelAction::Wait},
      std::pair{OrderStatus::Filled, CancelAction::Skip},
      std::pair{OrderStatus::Canceled, CancelAction::Skip},
      std::pair{OrderStatus::Rejected, CancelAction::Skip},
      std::pair{OrderStatus::Expired, CancelAction::Skip},
  };
  for (const auto& [status, want] : expected) {
    EXPECT_EQ(cancel_action_for(status), want)
        << order_status_name(status) << " 的撤单动作与矩阵不符";
  }
}

// Send 只在状态机认得的"可撤"状态下出现；Skip 必须都是幂等的（不改状态）。
TEST(DomainOrderMatrix, CancelSendOnlyWhenStateMachineAllowsIt) {
  for (const St from : kAllStates) {
    const OrderStatus status = status_of(from);
    const CancelAction action = cancel_action_for(status);
    if (action == CancelAction::Send) {
      EXPECT_TRUE(transition(status, CancelEvent{}).has_value())
          << order_status_name(status) << ": 判定可撤但状态机不允许 CancelEvent";
    }
    if (action == CancelAction::Skip) {
      // 幂等：对终态单发撤单必须是非法迁移（调用方据此跳过，不该发出去）。
      if (is_terminal(status)) {
        EXPECT_FALSE(transition(status, CancelEvent{}).has_value())
            << order_status_name(status) << ": 终态单发撤单必须是非法迁移";
      }
    }
    // 三种动作都必须有可读名字，日志里要能直接看出发生了什么。
    EXPECT_FALSE(std::string(cancel_action_name(action)).empty());
  }
}

// ---------------------------------------------------------------------------
// 6) 运行期守卫的领域层接线：往终态单打撤单必须留下可检索的证据。
//    领域层拒绝这条迁移是对的（5003），但拒绝本身不该悄无声息——
//    调用方本该先查状态机，线上出现要能 grep 到 tag=cancel_on_terminal。
// ---------------------------------------------------------------------------

// ---------------------------------------------------------------------------
// 守卫触发用例。每条守卫配一条，四件事缺一不可——缺任何一条，这条守卫都
// 可能"看起来存在、实际不存在"：
//   1. 记录数 +1        —— 证明真的走了记录路径，而不是被编译器折叠掉；
//   2. tag 精确匹配     —— 证明记的是这条不变量，不是别处违规混进来；
//   3. degraded 变 true —— 证明上层能据此决定停摆；
//   4. 进程没退出、库仍可用 —— 守卫不是 assert，违反之后必须能继续处理下一笔。
//
// 第 1 条是"守卫被优化掉"的唯一探测器：写成 QFT_ENSURE_MSG(false, ...) 时
// /O2 会把分支当不可达删掉，此时 2/3/4 都可能"看起来正常"，只有记录数会红。
// 命名约定 Guard.<tag>_Fires：scripts/check-invariants.ps1 按 `Guard.` 前缀
// 认定"这是触发用例，必须按四断言校验"，其余用例按行为用例校验。
// ---------------------------------------------------------------------------
TEST(Guard, cancel_on_terminal_Fires) {
  qft::core::reset_guard_state();
  Order o = order_in_state(St::Filled);  // 已成交，终态
  ASSERT_EQ(o.status, OrderStatus::Filled);

  const auto applied = apply_event(o, wrap(CancelEvent{}, 300));

  // 领域层先拒绝这条非法迁移，再谈留证。
  ASSERT_FALSE(applied.has_value());
  EXPECT_EQ(applied.error().code, Status::invalid_transition);

  // 1) 记录数 +1；2) tag 精确匹配；3) degraded。
  EXPECT_EQ(qft::core::guard_violation_count(), 1U)
      << "守卫未记录：可能被编译器当成不可达分支折叠了";
  EXPECT_TRUE(qft::core::guard_degraded());
  const auto records = qft::core::guard_violations();
  ASSERT_EQ(records.size(), 1U);
  EXPECT_EQ(records.front().tag, "cancel_on_terminal");

  // 4) 进程没退出：守卫不是 assert，违反之后领域层必须仍能正常工作。
  Order next = make_order(Qty{10});
  EXPECT_TRUE(apply_event(next, wrap(SubmitEvent{}, 1)).has_value())
      << "守卫触发后领域层必须仍可继续处理下一笔";
  qft::core::reset_guard_state();
}

// tag = command_on_terminal：终态单不得再收到撤单以外的命令。
TEST(Guard, command_on_terminal_Fires) {
  qft::core::reset_guard_state();
  Order o = order_in_state(St::Canceled);  // 已撤，终态
  ASSERT_EQ(o.status, OrderStatus::Canceled);

  // 往已撤的单上再发 submit，就是"把已经结束当成需要开始"。
  const auto applied = apply_event(o, wrap(SubmitEvent{}, 300));
  ASSERT_FALSE(applied.has_value());
  EXPECT_EQ(applied.error().code, Status::invalid_transition);

  EXPECT_EQ(qft::core::guard_violation_count(), 1U)
      << "守卫未记录：可能被编译器当成不可达分支折叠了";
  EXPECT_TRUE(qft::core::guard_degraded());
  const auto records = qft::core::guard_violations();
  ASSERT_EQ(records.size(), 1U);
  EXPECT_EQ(records.front().tag, "command_on_terminal");

  Order next = make_order(Qty{10});
  EXPECT_TRUE(apply_event(next, wrap(SubmitEvent{}, 1)).has_value())
      << "守卫触发后领域层必须仍可继续处理下一笔";
  qft::core::reset_guard_state();
}

// 正常路径（未受理前撤单 → 状态机说 Wait）不该触发守卫：
// 守卫只抓"违反不变量"，不是"记录一切"。
TEST(DomainOrderMatrix, LegalCommandPathsDoNotTriggerGuard) {
  qft::core::reset_guard_state();
  Order o = order_in_state(St::Accepted);
  ASSERT_TRUE(apply_event(o, wrap(CancelEvent{}, 310)).has_value());
  EXPECT_FALSE(qft::core::guard_degraded());
  EXPECT_EQ(qft::core::guard_violation_count(), 0U);
}

// ---------------------------------------------------------------------------
// 4) 随机事件流的不变量：穷举覆盖不到的"多步叠加"由它兜底。
// ---------------------------------------------------------------------------

OrderEventData random_event(std::mt19937& rng, Qty qty) {
  const int kind = static_cast<int>(rng() % kEvCount);
  const int q = 1 + static_cast<int>(rng() % static_cast<unsigned>(qty.v + 1));
  // 价格必须多样：只用同一个价格时，均价无论怎么算都等于它，
  // "均价落在 [min,max] 区间内"这种断言就完全失效。
  // 这里给三个价档，外加偶发的零价（未定价成交）。
  const int price_pick = static_cast<int>(rng() % 6);
  const std::int64_t price = price_pick == 0   ? 0
                             : price_pick == 1 ? 3'400'000'000LL
                             : price_pick == 2 ? 3'500'000'000LL
                             : price_pick == 3 ? 3'600'000'000LL
                             : price_pick == 4 ? 3'700'000'000LL
                                               : 3'800'000'000LL;
  switch (static_cast<Ev>(kind)) {
    case Ev::Submit: return SubmitEvent{};
    case Ev::Sent: return SentEvent{};
    case Ev::SendFail: return SendFailEvent{"发送失败"};
    case Ev::Ack: return AckEvent{};
    case Ev::AckFill:
      return AckFillEvent{Qty{q}, Price{Decimal::from_raw(price)}, 1};
    case Ev::Reject: return RejectEvent{"柜台拒单"};
    case Ev::Timeout: return TimeoutEvent{};
    case Ev::Fill:
      return FillEvent{Qty{q}, Price{Decimal::from_raw(price)}, "t" + std::to_string(q), 1};
    case Ev::Cancel: return CancelEvent{};
    case Ev::Canceled: return CanceledEvent{};
    case Ev::Expire: return ExpireEvent{};
    case Ev::Query: {
      const OrderStatus confirmed = static_cast<OrderStatus>(rng() % kStCount);
      return QueryEvent{confirmed, Qty{q}, Price{Decimal::from_raw(price)}, "查询确认"};
    }
    case Ev::Count: break;
  }
  return SubmitEvent{};
}

TEST(DomainOrderMatrix, RandomEventStreamsKeepInvariants) {
  std::mt19937 rng(20261208u);  // 固定种子：失败必须可复现
  constexpr int kIterations = 20000;
  for (int iter = 0; iter < kIterations; ++iter) {
    const Qty qty{1 + static_cast<std::int64_t>(rng() % 10)};
    Order o = make_order(qty);
    EventSeq seq = 1;

    bool terminal_seen = false;
    Qty filled{0};
    // 均价必须落在"实际参与定价的成交价"区间内。
    std::int64_t hull_min = 0;
    std::int64_t hull_max = 0;
    bool hull_valid = false;

    const int steps = 1 + static_cast<int>(rng() % 12);
    for (int i = 0; i < steps; ++i) {
      const auto data = random_event(rng, qty);
      const Snapshot before = snapshot_of(o);
      const std::int64_t priced_before = o.priced_qty.v;
      const std::int64_t filled_before = o.filled.v;
      const Decimal avg_before = o.avg_fill_price;
      // 本次事件自称的累计量：用来判断它是不是"迟到/旧"的回报。
      std::int64_t event_cumulative = -1;
      if (const auto* fill = std::get_if<FillEvent>(&data)) {
        event_cumulative = fill->cumulative_qty.v;
      } else if (const auto* ack = std::get_if<AckFillEvent>(&data)) {
        event_cumulative = ack->cumulative_qty.v;
      }
      const auto applied = apply_event(o, wrap(data, seq++));

      if (!applied) {
        EXPECT_EQ(applied.error().code, Status::invalid_transition);
        EXPECT_TRUE(snapshot_of(o) == before) << "报错后订单必须保持原样";
        continue;
      }

      // 终态不可再变。
      if (terminal_seen) {
        EXPECT_EQ(o.status, before.status) << "终态之后状态不得再变";
      }
      if (is_terminal(o.status)) terminal_seen = true;

      // 累计成交量单调不减，且不超过委托量。
      EXPECT_GE(o.filled.v, filled.v) << "累计成交量不得倒退";
      EXPECT_LE(o.filled.v, qty.v) << "累计成交量不得超过委托量";
      filled = o.filled;

      // 定价进度不超过已成交量。
      EXPECT_LE(o.priced_qty.v, o.filled.v) << "定价手数不得超过已成交手数";

      // 迟到回报（累计量不超过已定价手数）不得改动均价与定价进度。
      // 这是 ADR-034 的核心不变量：旧成交回放不得重算均价、不得撑大定价进度。
      // 没有这条断言，均价逐笔漂移这类 bug 会被"均价仍在 [min,max] 区间内"
      // 这种弱断言放过——区间断言对"权重算错"根本不敏感。
      if (event_cumulative >= 0 && event_cumulative <= priced_before && priced_before > 0) {
        EXPECT_EQ(o.priced_qty.v, priced_before) << "迟到回报不得推进定价进度";
        EXPECT_EQ(o.avg_fill_price.raw(), avg_before.raw()) << "迟到回报不得重算均价";
        EXPECT_EQ(o.filled.v, filled_before) << "迟到回报不得改动累计成交量";
      }

      // 均价落在参与定价的成交价区间内。
      if (o.priced_qty.v > priced_before) {
        std::int64_t price = 0;
        if (const auto* fill = std::get_if<FillEvent>(&data)) {
          price = fill->price.v.raw();
        } else if (const auto* ack = std::get_if<AckFillEvent>(&data)) {
          price = ack->price.v.raw();
        }
        if (price > 0) {
          if (!hull_valid) {
            hull_min = price;
            hull_max = price;
            hull_valid = true;
          } else {
            hull_min = std::min(hull_min, price);
            hull_max = std::max(hull_max, price);
          }
        }
      }
      if (hull_valid && o.priced_qty.v > 0) {
        EXPECT_GE(o.avg_fill_price.raw(), hull_min - 8) << "均价不得低于成交价下界";
        EXPECT_LE(o.avg_fill_price.raw(), hull_max + 8) << "均价不得高于成交价上界";
      }
    }
  }
}

}  // namespace
