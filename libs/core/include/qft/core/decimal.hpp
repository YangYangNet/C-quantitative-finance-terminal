#pragma once

#include <compare>
#include <cstdint>
#include <limits>
#include <string>
#include <string_view>

#include "qft/core/result.hpp"

namespace qft::core {

// 可移植的饱和算术：MSVC 没有 __int128，用无符号中间量做溢出检测。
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

// 两个 1e-8 定点数相乘再除回 1e-8：mul_fixed8(a,b) = round(a*b/1e8)。
// 用 128 位中间量，避免 a*b 在 int64 内截断（例如 price_raw × qty_raw）。
[[nodiscard]] std::int64_t mul_fixed8(std::int64_t a_raw, std::int64_t b_raw) noexcept;

// 饱和运算是否裁剪过结果：乘法前先判断，便于置粘性错误标志。
[[nodiscard]] inline constexpr bool mul_overflows(std::int64_t a, std::int64_t b) noexcept {
  if (a == 0 || b == 0) return false;
  const bool negative = (a < 0) != (b < 0);
  const auto magnitude = [](std::int64_t v) noexcept {
    return v < 0 ? static_cast<std::uint64_t>(-(v + 1)) + 1ULL
                 : static_cast<std::uint64_t>(v);
  };
  const std::uint64_t limit =
      negative ? static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max()) + 1ULL
               : static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max());
  return magnitude(a) > limit / magnitude(b);
}

// 值 = raw / 1e8，raw 为 int64；范围约 ±922 亿（以元计），精度 1e-8。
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

  // 严格解析：可选符号、整数部分、最多 8 位小数；溢出时饱和。
  static Result<Decimal> parse(std::string_view text);

  // 四舍五入到指定小数位（decimals 取 0..8）。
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
// 饱和取负：INT64_MIN 的数学相反数 +2^63 超出 int64，饱和到 INT64_MAX。
// 注意此时符号确实翻转（负→正）——这是饱和语义的必然结果，不是回绕 bug；
// 未饱和时 -x 严格保持相反数。需要严格语义的调用方应先排除 min。
constexpr Decimal operator-(Decimal a) noexcept {
  return Decimal::from_raw(a.raw_ == std::numeric_limits<std::int64_t>::min()
                               ? std::numeric_limits<std::int64_t>::max()
                               : -a.raw_);
}

}  // namespace qft::core
