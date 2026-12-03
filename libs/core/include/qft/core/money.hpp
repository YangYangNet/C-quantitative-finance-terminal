#pragma once

#include <compare>
#include <cstdint>
#include <string>

#include "qft/core/decimal.hpp"
#include "qft/core/overflow.hpp"

namespace qft::core {

// 单位进类型：Price、Money、Qty 之间不提供隐式转换，禁止误加。
struct Price {
  Decimal v{};
  friend auto operator<=>(const Price&, const Price&) noexcept = default;
};

struct Money {
  Decimal v{};
  friend auto operator<=>(const Money&, const Money&) noexcept = default;
};

struct Qty {
  std::int64_t v{0};
  friend auto operator<=>(const Qty&, const Qty&) noexcept = default;
};

inline Price price_from_raw(std::int64_t raw) noexcept { return Price{Decimal::from_raw(raw)}; }
inline Money money_from_raw(std::int64_t raw) noexcept { return Money{Decimal::from_raw(raw)}; }

// 名义金额；饱和语义，并在溢出时置算术错误标志（arithmetic_overflow()）。
// 需要严格错误的路径应先检查标志，或使用 Decimal::parse 等 Result 接口。
inline Money operator*(Price p, Qty q) noexcept {
  if (mul_overflows(p.v.raw(), q.v)) detail::arithmetic_overflow_flag = true;
  return money_from_raw(saturated_mul(p.v.raw(), q.v));
}

// 仅用于费用/滑点，内部定点化；禁止用 double 累加余额。
inline Money operator*(Money m, double ratio) noexcept { return Money{m.v.mul_ratio(ratio)}; }

inline Money operator+(Money a, Money b) noexcept { return Money{a.v + b.v}; }
inline Money operator-(Money a, Money b) noexcept { return Money{a.v - b.v}; }
inline Price operator+(Price a, Price b) noexcept { return Price{a.v + b.v}; }
inline Price operator-(Price a, Price b) noexcept { return Price{a.v - b.v}; }
inline Qty operator+(Qty a, Qty b) noexcept { return Qty{saturated_add(a.v, b.v)}; }
inline Qty operator-(Qty a, Qty b) noexcept { return Qty{saturated_sub(a.v, b.v)}; }

[[nodiscard]] std::string to_string(Price p, int decimals = 2);
[[nodiscard]] std::string to_string(Money m, int decimals = 2);
[[nodiscard]] std::string to_string(Qty q);

}  // namespace qft::core
