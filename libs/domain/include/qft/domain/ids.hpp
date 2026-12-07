#pragma once

#include <qft/core/decimal.hpp>
#include <qft/core/time.hpp>

#include <compare>
#include <cstdint>
#include <string>
#include <string_view>

// 领域基础类型：严格按 docs/architecture/domain-model.md §2/§3 落地。
// 只依赖 core（标准库 + 定点 + 时间），不出现 Qt / duckdb / CTP / storage。
namespace qft::domain {

using Timestamp = qft::core::Timestamp;
using Decimal = qft::core::Decimal;

// 强类型金额/价格/数量：编译期禁止 Price + Qty 之类的混算。
struct Price {
  Decimal v{};
  friend bool operator==(Price, Price) noexcept = default;
  friend auto operator<=>(Price, Price) noexcept = default;
};
struct Money {
  Decimal v{};
  friend bool operator==(Money, Money) noexcept = default;
  friend auto operator<=>(Money, Money) noexcept = default;
};
// 数量为整数手/股/张。文档 §2 定义为 int64_t，不用定点。
struct Qty {
  std::int64_t v{0};
  friend bool operator==(Qty, Qty) noexcept = default;
  friend auto operator<=>(Qty, Qty) noexcept = default;
};

// 名义金额：Price × Qty，用 core 的 1e-8 定点乘，饱和不回绕。
[[nodiscard]] inline Money operator*(Price price, Qty qty) noexcept {
  return Money{Decimal::from_raw(qft::core::mul_fixed8(price.v.raw(), qty.v))};
}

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
