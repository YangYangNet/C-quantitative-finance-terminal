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

}  // namespace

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
  const std::int64_t product = saturated_mul(raw_, factor);
  const std::int64_t quotient = product / kScale;
  const std::int64_t remainder = product % kScale;
  const std::int64_t magnitude = remainder < 0 ? -remainder : remainder;
  const std::int64_t rounded = magnitude * 2 >= kScale ? quotient + (product < 0 ? -1 : 1)
                                                       : quotient;
  return Decimal::from_raw(rounded);
}

}  // namespace qft::core
