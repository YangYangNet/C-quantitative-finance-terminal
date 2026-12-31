#pragma once

#include <compare>
#include <cstdint>
#include <limits>
#include <string>
#include <string_view>

#include "qft/core/result.hpp"

namespace qft::core {

// 可移植饱和算术：MSVC 无 __int128，用无符号中间量检测溢出。
[[nodiscard]] inline constexpr std::int64_t saturated_add(std::int64_t a,
                                                          std::int64_t b) noexcept {
  if (b > 0 && a > std::numeric_limits<std::int64_t>::max() - b) {
    return std::numeric_limits<std::int64_t>::max();
  }
  if (b < 0 && a < std::numeric_limits<std::int64_t>::min() - b) {
    return std::numeric_limits<std::int64_t>::min();
  }
  return a + b;
}

[[nodiscard]] inline constexpr std::int64_t saturated_sub(std::int64_t a,
                                                          std::int64_t b) noexcept {
  if (b < 0 && a > std::numeric_limits<std::int64_t>::max() + b) {
    return std::numeric_limits<std::int64_t>::max();
  }
  if (b > 0 && a < std::numeric_limits<std::int64_t>::min() + b) {
    return std::numeric_limits<std::int64_t>::min();
  }
  return a - b;
}

[[nodiscard]] inline constexpr std::int64_t saturated_mul(std::int64_t a,
                                                          std::int64_t b) noexcept {
  if (a == 0 || b == 0) return 0;
  const bool negative = (a < 0) != (b < 0);
  const auto magnitude = [](std::int64_t v) noexcept {
    return v < 0 ? static_cast<std::uint64_t>(-(v + 1)) + 1ULL
                 : static_cast<std::uint64_t>(v);
  };
  const std::uint64_t ua = magnitude(a);
  const std::uint64_t ub = magnitude(b);
  const std::uint64_t limit =
      negative ? static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max()) + 1ULL
               : static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max());
  if (ua != 0 && ub > limit / ua) {
    return negative ? std::numeric_limits<std::int64_t>::min()
                    : std::numeric_limits<std::int64_t>::max();
  }
  const std::uint64_t product = ua * ub;
  if (negative) {
    if (product == static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max()) + 1ULL) {
      return std::numeric_limits<std::int64_t>::min();
    }
    return -static_cast<std::int64_t>(product);
  }
  return static_cast<std::int64_t>(product);
}

[[nodiscard]] inline constexpr bool mul_overflows(std::int64_t a, std::int64_t b) noexcept {
  if (a == 0 || b == 0) return false;
  const auto magnitude = [](std::int64_t v) noexcept {
    return v < 0 ? static_cast<std::uint64_t>(-(v + 1)) + 1ULL
                 : static_cast<std::uint64_t>(v);
  };
  const bool negative = (a < 0) != (b < 0);
  const std::uint64_t limit =
      negative ? static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max()) + 1ULL
               : static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max());
  return magnitude(a) > limit / magnitude(b);
}

// 两个 1e-8 定点数相乘再除回 1e-8：mul_fixed8(a, b) = round(a * b / 1e8)。
// 用 128 位中间量，避免 a*b 在 int64 内截断；饱和并置线程局部溢出标志。
[[nodiscard]] std::int64_t mul_fixed8(std::int64_t a_raw, std::int64_t b_raw) noexcept;
// round(a * b / c)，128 位中间量；c 必须 > 0；舍入为 half away from zero，越界饱和。
[[nodiscard]] std::int64_t mul_div_round(std::int64_t a, std::int64_t b, std::int64_t c) noexcept;
[[nodiscard]] bool arithmetic_overflow() noexcept;
void clear_arithmetic_overflow() noexcept;

// 值 = raw / 1e8，raw 为 int64；精度 1e-8，禁止用 double 累加资金。
class Decimal {
 public:
  static constexpr std::int64_t kScale = 100'000'000;

  constexpr Decimal() = default;
  static constexpr Decimal from_raw(std::int64_t raw) noexcept {
    Decimal d;
    d.raw_ = raw;
    return d;
  }

  [[nodiscard]] constexpr std::int64_t raw() const noexcept { return raw_; }

  // 严格解析：可选符号、整数部分、最多 8 位小数。
  static Result<Decimal> parse(std::string_view text);

  // 四舍五入到指定小数位（0..8）。
  [[nodiscard]] std::string to_string(int decimals = 2) const;

  [[nodiscard]] Decimal mul_ratio(double ratio) const noexcept;
  [[nodiscard]] Decimal mul_integer(std::int64_t n) const noexcept;

  friend constexpr Decimal operator+(Decimal a, Decimal b) noexcept;
  friend constexpr Decimal operator-(Decimal a, Decimal b) noexcept;
  friend constexpr Decimal operator-(Decimal a) noexcept;
  friend constexpr bool operator==(Decimal, Decimal) noexcept = default;
  friend constexpr auto operator<=>(Decimal, Decimal) noexcept = default;

 private:
  std::int64_t raw_{0};
};

constexpr Decimal operator+(Decimal a, Decimal b) noexcept {
  return Decimal::from_raw(saturated_add(a.raw_, b.raw_));
}
constexpr Decimal operator-(Decimal a, Decimal b) noexcept {
  return Decimal::from_raw(saturated_sub(a.raw_, b.raw_));
}
constexpr Decimal operator-(Decimal a) noexcept {
  return Decimal::from_raw(a.raw_ == std::numeric_limits<std::int64_t>::min()
                               ? std::numeric_limits<std::int64_t>::max()
                               : -a.raw_);
}

}  // namespace qft::core
