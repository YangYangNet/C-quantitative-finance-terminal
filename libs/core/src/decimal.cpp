#include "qft/core/decimal.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>

namespace qft::core {

namespace {

bool is_digit(char c) noexcept { return c >= '0' && c <= '9'; }

std::int64_t pow10(int exponent) noexcept {
  std::int64_t value = 1;
  for (int i = 0; i < exponent; ++i) value *= 10;
  return value;
}

// MSVC 没有 __int128；用 32 位 limbs 手写 64×64→128 乘法与 128/64 除法，
// 保证 raw(1e-8 标度) × ratio 的中间量不再被 int64 截断。
struct U128 {
  std::uint64_t hi;
  std::uint64_t lo;
};

U128 mul_u64(std::uint64_t a, std::uint64_t b) noexcept {
  const std::uint64_t a0 = a & 0xffffffffULL, a1 = a >> 32;
  const std::uint64_t b0 = b & 0xffffffffULL, b1 = b >> 32;
  const std::uint64_t p00 = a0 * b0;
  const std::uint64_t p01 = a0 * b1;
  const std::uint64_t p10 = a1 * b0;
  const std::uint64_t p11 = a1 * b1;
  const std::uint64_t mid =
      (p00 >> 32) + (p01 & 0xffffffffULL) + (p10 & 0xffffffffULL);
  return U128{p11 + (p01 >> 32) + (p10 >> 32) + (mid >> 32),
              (p00 & 0xffffffffULL) | (mid << 32)};
}

// 除数 d 必须 > 0；逐 32 位长除法，余数始终 < d（本处 d=kScale=1e8 < 2^32）。
std::int64_t mul_ratio_raw(std::int64_t raw, std::int64_t factor) noexcept {
  const bool negative = (raw < 0) != (factor < 0);
  const auto magnitude = [](std::int64_t v) noexcept {
    return v < 0 ? static_cast<std::uint64_t>(-(v + 1)) + 1ULL
                 : static_cast<std::uint64_t>(v);
  };
  const U128 product = mul_u64(magnitude(raw), magnitude(factor));

  U128 quotient{0, 0};
  std::uint64_t rem = 0;
  const std::uint64_t d = static_cast<std::uint64_t>(Decimal::kScale);
  const std::uint64_t parts[4] = {product.hi >> 32, product.hi & 0xffffffffULL,
                                  product.lo >> 32, product.lo & 0xffffffffULL};
  for (std::uint64_t part : parts) {
    const std::uint64_t cur = (rem << 32) | part;  // rem < d < 2^32，不会溢出
    const std::uint64_t digit = cur / d;
    rem = cur % d;
    quotient.hi = (quotient.hi << 32) | (quotient.lo >> 32);
    quotient.lo = (quotient.lo << 32) | digit;
  }
  if (rem * 2 >= d) {  // 四舍五入（half away from zero，符号后处理）
    ++quotient.lo;
    if (quotient.lo == 0) ++quotient.hi;
  }

  constexpr std::uint64_t kMax =
      static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max());
  if (negative) {
    if (quotient.hi != 0 || quotient.lo > kMax + 1)
      return std::numeric_limits<std::int64_t>::min();
    if (quotient.lo == kMax + 1) return std::numeric_limits<std::int64_t>::min();
    return -static_cast<std::int64_t>(quotient.lo);
  }
  if (quotient.hi != 0 || quotient.lo > kMax)
    return std::numeric_limits<std::int64_t>::max();
  return static_cast<std::int64_t>(quotient.lo);
}

}  // namespace

std::int64_t mul_fixed8(std::int64_t a_raw, std::int64_t b_raw) noexcept {
  return mul_ratio_raw(a_raw, b_raw);
}

Result<Decimal> Decimal::parse(std::string_view text) {
  if (text.empty()) {
    return Result<Decimal>::fail(make_error(Status::numeric_parse_error, "空的价格字符串"));
  }

  std::size_t pos = 0;
  bool negative = false;
  if (text[pos] == '+' || text[pos] == '-') {
    negative = text[pos] == '-';
    ++pos;
  }
  if (pos >= text.size()) {
    return Result<Decimal>::fail(make_error(Status::numeric_parse_error, "缺少数字部分"));
  }

  std::int64_t whole = 0;
  int whole_digits = 0;
  for (; pos < text.size() && is_digit(text[pos]); ++pos) {
    whole = saturated_add(saturated_mul(whole, 10), text[pos] - '0');
    ++whole_digits;
  }
  if (whole_digits == 0) {
    return Result<Decimal>::fail(make_error(Status::numeric_parse_error, "整数部分不合法"));
  }

  std::int64_t fraction = 0;
  int fraction_digits = 0;
  if (pos < text.size() && text[pos] == '.') {
    ++pos;
    for (; pos < text.size() && is_digit(text[pos]); ++pos) {
      if (fraction_digits >= 8) {
        return Result<Decimal>::fail(
            make_error(Status::numeric_parse_error, "小数位超过 8 位"));
      }
      fraction = fraction * 10 + (text[pos] - '0');
      ++fraction_digits;
    }
  }
  if (pos != text.size()) {
    return Result<Decimal>::fail(make_error(Status::numeric_parse_error, "包含非法字符"));
  }

  while (fraction_digits < 8) {
    fraction *= 10;
    ++fraction_digits;
  }

  std::int64_t raw = saturated_add(saturated_mul(whole, kScale), fraction);
  if (negative) raw = -raw;
  return Decimal::from_raw(raw);
}

std::string Decimal::to_string(int decimals) const {
  const int digits = std::clamp(decimals, 0, 8);
  // 先把 raw 缩放到目标精度（例如 2 位小数 -> raw/1e6），四舍五入后再拆整数/小数部分。
  const std::int64_t factor = pow10(8 - digits);
  const std::int64_t quotient = raw_ / factor;
  const std::int64_t remainder = raw_ % factor;
  const std::uint64_t remainder_magnitude =
      remainder < 0 ? static_cast<std::uint64_t>(-(remainder + 1)) + 1ULL
                    : static_cast<std::uint64_t>(remainder);

  std::int64_t scaled = quotient;
  if (remainder_magnitude * 2ULL >= static_cast<std::uint64_t>(factor)) {
    scaled += raw_ < 0 ? -1 : 1;
  }

  const bool negative = scaled < 0;
  const std::uint64_t magnitude = scaled < 0
                                      ? static_cast<std::uint64_t>(-(scaled + 1)) + 1ULL
                                      : static_cast<std::uint64_t>(scaled);
  const std::uint64_t base = static_cast<std::uint64_t>(pow10(digits));
  std::string out = (negative ? "-" : "") + std::to_string(magnitude / base);
  if (digits == 0) return out;

  const std::string fraction_text = std::to_string(magnitude % base);
  out.push_back('.');
  out.append(static_cast<std::size_t>(digits) - fraction_text.size(), '0');
  out.append(fraction_text);
  return out;
}

Decimal Decimal::mul_integer(std::int64_t n) const noexcept {
  return Decimal::from_raw(saturated_mul(raw_, n));
}

Decimal Decimal::mul_ratio(double ratio) const noexcept {
  if (!std::isfinite(ratio)) return Decimal{};
  // ratio 量化成 1e-8 定点因子后用 128 位中间量算 raw*factor/kScale。
  // 旧实现先 saturated_mul(raw, factor) 再除 kScale，raw 已带 1e-8 标度，
  // 导致乘积被放大 1e16 倍：价格 > 922 元即饱和成 922.33720369。
  const double scaled = ratio * static_cast<double>(kScale);
  if (scaled > static_cast<double>(std::numeric_limits<std::int64_t>::max())) {
    return Decimal::from_raw(raw_ >= 0 ? std::numeric_limits<std::int64_t>::max()
                                       : std::numeric_limits<std::int64_t>::min());
  }
  if (scaled < static_cast<double>(std::numeric_limits<std::int64_t>::min())) {
    return Decimal::from_raw(raw_ >= 0 ? std::numeric_limits<std::int64_t>::min()
                                       : std::numeric_limits<std::int64_t>::max());
  }
  const std::int64_t factor = static_cast<std::int64_t>(std::llround(scaled));
  return Decimal::from_raw(mul_ratio_raw(raw_, factor));
}

}  // namespace qft::core
