#include <qft/market_ctp/ctp_types.hpp>

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifdef _WIN32
#include <windows.h>
#endif

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <string>

namespace qft::market_ctp {
namespace {

bool parse_digits(std::string_view text, std::size_t offset, std::size_t count,
                  int* out) noexcept {
  if (offset + count > text.size()) return false;
  int value = 0;
  for (std::size_t i = 0; i < count; ++i) {
    const char c = text[offset + i];
    if (c < '0' || c > '9') return false;
    value = value * 10 + (c - '0');
  }
  *out = value;
  return true;
}

// Howard Hinnant 的 civil-date -> days 算法；只用于把 CTP 的 YYYYMMDD
// 编成 epoch ns 键，不参与任何交易日推算（TradingDay 永远取 CTP 原值）。
constexpr std::int64_t days_from_civil(int year, unsigned month, unsigned day) noexcept {
  year -= month <= 2 ? 1 : 0;
  const std::int64_t era = (year >= 0 ? year : year - 399) / 400;
  const unsigned yoe = static_cast<unsigned>(year - era * 400);
  const unsigned mp = month > 2 ? month - 3 : month + 9;
  const unsigned doy = (153u * mp + 2u) / 5u + day - 1u;
  const unsigned doe = yoe * 365u + yoe / 4u - yoe / 100u + doy;
  return era * 146097 + static_cast<std::int64_t>(doe) - 719468;
}

}  // namespace

std::optional<std::int64_t> ctp_session_time_ns(std::string_view trading_day,
                                                std::string_view update_time,
                                                std::int32_t update_millisec) noexcept {
  if (trading_day.size() != 8 || update_time.size() != 8) return std::nullopt;
  if (update_time[2] != ':' || update_time[5] != ':') return std::nullopt;
  int year = 0;
  int month = 0;
  int day = 0;
  int hour = 0;
  int minute = 0;
  int second = 0;
  if (!parse_digits(trading_day, 0, 4, &year) ||
      !parse_digits(trading_day, 4, 2, &month) ||
      !parse_digits(trading_day, 6, 2, &day) ||
      !parse_digits(update_time, 0, 2, &hour) ||
      !parse_digits(update_time, 3, 2, &minute) ||
      !parse_digits(update_time, 6, 2, &second)) {
    return std::nullopt;
  }
  if (month < 1 || month > 12 || day < 1 || day > 31 || hour > 23 || minute > 59 ||
      second > 59 || update_millisec < 0 || update_millisec > 999) {
    return std::nullopt;
  }
  const std::int64_t days = days_from_civil(year, static_cast<unsigned>(month),
                                            static_cast<unsigned>(day));
  // int64 ns 只能表示约 ±292 年；越界直接拒绝，避免回绕成"过去"的时间戳。
  constexpr std::int64_t kMaxDays = 106751;
  if (days < -kMaxDays || days > kMaxDays) return std::nullopt;
  const std::int64_t seconds = days * 86'400 + hour * 3'600 + minute * 60 + second;
  if (seconds > 9'223'372'036LL || seconds < -9'223'372'036LL) return std::nullopt;
  return seconds * 1'000'000'000LL + static_cast<std::int64_t>(update_millisec) * 1'000'000LL;
}

std::optional<std::int64_t> ctp_price_to_raw(double price) noexcept {
  if (!std::isfinite(price) || price < 0.0) return std::nullopt;
  const long double scaled = static_cast<long double>(price) * 100'000'000.0L;
  if (scaled > static_cast<long double>(std::numeric_limits<std::int64_t>::max())) {
    return std::nullopt;
  }
  return static_cast<std::int64_t>(std::llround(scaled));
}

std::optional<std::string> gbk_to_utf8(std::string_view bytes) {
#ifdef _WIN32
  if (bytes.empty()) return std::string{};
  if (bytes.size() > static_cast<std::size_t>((std::numeric_limits<int>::max)())) {
    return std::nullopt;
  }
  const int byte_count = static_cast<int>(bytes.size());
  const int wide_count = MultiByteToWideChar(936, MB_ERR_INVALID_CHARS, bytes.data(),
                                             byte_count, nullptr, 0);
  if (wide_count <= 0) return std::nullopt;
  std::wstring wide(static_cast<std::size_t>(wide_count), L'\0');
  if (MultiByteToWideChar(936, MB_ERR_INVALID_CHARS, bytes.data(), byte_count,
                          wide.data(), wide_count) != wide_count) {
    return std::nullopt;
  }
  const int utf8_count = WideCharToMultiByte(CP_UTF8, 0, wide.data(), wide_count, nullptr, 0,
                                             nullptr, nullptr);
  if (utf8_count <= 0) return std::nullopt;
  std::string utf8(static_cast<std::size_t>(utf8_count), '\0');
  if (WideCharToMultiByte(CP_UTF8, 0, wide.data(), wide_count, utf8.data(), utf8_count,
                          nullptr, nullptr) != utf8_count) {
    return std::nullopt;
  }
  return utf8;
#else
  (void)bytes;
  return std::nullopt;
#endif
}

}  // namespace qft::market_ctp
