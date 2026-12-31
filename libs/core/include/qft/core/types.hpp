#pragma once

#include <compare>
#include <cstdint>
#include <string>

#include "qft/core/decimal.hpp"

namespace qft::core {

// UTC 纳秒时间戳；引擎内只使用逻辑时间，绝不读取系统时钟。
using Timestamp = std::int64_t;
using InstrumentId = std::uint32_t;
using RunId = std::uint64_t;
using DecisionId = std::uint64_t;

// 单位进类型：Price / Money / Qty 之间不提供隐式转换，防止误加。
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

[[nodiscard]] inline Price price_from_raw(std::int64_t raw) noexcept {
  return Price{Decimal::from_raw(raw)};
}
[[nodiscard]] inline Money money_from_raw(std::int64_t raw) noexcept {
  return Money{Decimal::from_raw(raw)};
}

// price raw(1e-8 元) × qty(整数股) = money raw(1e-8 元)，不经浮点。
[[nodiscard]] inline Money operator*(Price p, Qty q) noexcept {
  return money_from_raw(saturated_mul(p.v.raw(), q.v));
}

[[nodiscard]] inline Money operator*(Money m, double ratio) noexcept {
  return Money{m.v.mul_ratio(ratio)};
}
[[nodiscard]] inline Money operator*(Money m, std::int64_t n) noexcept {
  return Money{m.v.mul_integer(n)};
}
[[nodiscard]] inline Money operator+(Money a, Money b) noexcept {
  return Money{a.v + b.v};
}
[[nodiscard]] inline Money operator-(Money a, Money b) noexcept {
  return Money{a.v - b.v};
}
[[nodiscard]] inline Price operator+(Price a, Price b) noexcept {
  return Price{a.v + b.v};
}
[[nodiscard]] inline Price operator-(Price a, Price b) noexcept {
  return Price{a.v - b.v};
}
[[nodiscard]] inline Qty operator+(Qty a, Qty b) noexcept {
  return Qty{saturated_add(a.v, b.v)};
}
[[nodiscard]] inline Qty operator-(Qty a, Qty b) noexcept {
  return Qty{saturated_sub(a.v, b.v)};
}

[[nodiscard]] std::string to_string(Price p, int decimals = 2);
[[nodiscard]] std::string to_string(Money m, int decimals = 2);
[[nodiscard]] std::string to_string(Qty q);

}  // namespace qft::core
