#pragma once

#include <qft/core/decimal.hpp>
#include <qft/core/money.hpp>
#include <qft/core/time.hpp>

#include <cstdint>
#include <string>
#include <string_view>

// 领域基础类型：严格按 docs/architecture/domain-model.md §2/§3 落地。
// 只依赖 core（标准库 + 定点 + 时间），不出现 Qt / duckdb / CTP / storage。
namespace qft::domain {

using Timestamp = qft::core::Timestamp;
using Decimal = qft::core::Decimal;

// 金额/价格/数量统一复用 core::money.hpp：那里已定义 strong typedef 与
// Price × Qty 的饱和乘（溢出置 arithmetic_overflow_flag），domain 不再另造一套。
// 两套实现曾带来两种舍入/溢出语义（domain 的 mul_fixed8 会多除一次 1e8），
// 正是 ADR-026 要避免的重复——从 Price 就开始收敛，不留给 Fill。
using Price = qft::core::Price;
using Money = qft::core::Money;
using Qty = qft::core::Qty;

using InstrumentId = std::uint32_t;  // 0 = 无效
inline constexpr InstrumentId kInvalidInstrument = 0;

using OrderId = std::uint64_t;       // 本地单调递增，0 = 无效
inline constexpr OrderId kInvalidOrder = 0;

using FillId = std::uint64_t;
using StrategyId = std::uint32_t;
using EventSeq = std::uint64_t;      // 事件全局单调递增，重放/幂等键

// 客户端订单号：幂等键，策略内唯一，≤ 32 字符。
// CTP 的 OrderRef 是数字，由适配器单独分配并维护映射（文档 §3）。
struct ClientOrderId {
  std::string bytes{};
  [[nodiscard]] std::string_view view() const noexcept { return bytes; }
  friend bool operator==(const ClientOrderId&, const ClientOrderId&) noexcept = default;
};

}  // namespace qft::domain
