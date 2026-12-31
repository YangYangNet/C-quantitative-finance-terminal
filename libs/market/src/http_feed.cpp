#include "qft/market/http_feed.hpp"

#include <algorithm>
#include <chrono>
#include <string>

#include <windows.h>
#include <winhttp.h>

#include "qft/market/tencent_quote.hpp"

namespace qft::market {

namespace {

struct InternetHandle {
  HINTERNET handle{nullptr};
  ~InternetHandle() {
    if (handle != nullptr) WinHttpCloseHandle(handle);
  }
  InternetHandle() = default;
  InternetHandle(const InternetHandle&) = delete;
  InternetHandle& operator=(const InternetHandle&) = delete;
};

std::wstring widen_ascii(const std::string& text) {
  return std::wstring(text.begin(), text.end());
}

}  // namespace

namespace detail {

core::Result<std::string> http_get(const std::wstring& host, const std::wstring& path,
                                   std::int64_t& latency_ms) {
  InternetHandle session;
  session.handle = WinHttpOpen(L"qft/0.1", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
                               WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
  if (session.handle == nullptr) {
    return core::Result<std::string>::fail(core::make_error(
        core::Status::io_error, "WinHttpOpen 失败", __FILE__, __LINE__));
  }
  WinHttpSetTimeouts(session.handle, 5000, 5000, 5000, 10000);

  InternetHandle connect;
  connect.handle = WinHttpConnect(session.handle, host.c_str(), INTERNET_DEFAULT_HTTPS_PORT, 0);
  if (connect.handle == nullptr) {
    return core::Result<std::string>::fail(core::make_error(
        core::Status::io_error, "WinHttpConnect 失败", __FILE__, __LINE__));
  }

  InternetHandle request;
  request.handle = WinHttpOpenRequest(connect.handle, L"GET", path.c_str(), nullptr,
                                      WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                                      WINHTTP_FLAG_SECURE);
  if (request.handle == nullptr) {
    return core::Result<std::string>::fail(core::make_error(
        core::Status::io_error, "WinHttpOpenRequest 失败", __FILE__, __LINE__));
  }

  const auto started = std::chrono::steady_clock::now();
  if (!WinHttpSendRequest(request.handle, WINHTTP_NO_ADDITIONAL_HEADERS, 0,
                          WINHTTP_NO_REQUEST_DATA, 0, 0, 0)) {
    return core::Result<std::string>::fail(core::make_error(
        core::Status::io_error, "WinHttpSendRequest 失败", __FILE__, __LINE__));
  }
  if (!WinHttpReceiveResponse(request.handle, nullptr)) {
    return core::Result<std::string>::fail(core::make_error(
        core::Status::io_error, "WinHttpReceiveResponse 失败", __FILE__, __LINE__));
  }

  DWORD status = 0;
  DWORD status_size = sizeof(status);
  if (!WinHttpQueryHeaders(request.handle,
                           WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                           WINHTTP_HEADER_NAME_BY_INDEX, &status, &status_size,
                           WINHTTP_NO_HEADER_INDEX)) {
    return core::Result<std::string>::fail(core::make_error(
        core::Status::io_error, "WinHttpQueryHeaders 失败", __FILE__, __LINE__));
  }
  if (status != 200) {
    return core::Result<std::string>::fail(core::make_error(
        core::Status::io_error, "行情源返回 HTTP " + std::to_string(status), __FILE__, __LINE__));
  }

  std::string body;
  while (true) {
    DWORD available = 0;
    if (!WinHttpQueryDataAvailable(request.handle, &available)) {
      return core::Result<std::string>::fail(core::make_error(
          core::Status::io_error, "WinHttpQueryDataAvailable 失败", __FILE__, __LINE__));
    }
    if (available == 0) break;
    std::string chunk(available, '\0');
    DWORD read = 0;
    if (!WinHttpReadData(request.handle, chunk.data(), available, &read)) {
      return core::Result<std::string>::fail(core::make_error(
          core::Status::io_error, "WinHttpReadData 失败", __FILE__, __LINE__));
    }
    if (read == 0) break;
    body.append(chunk.data(), read);
  }

  latency_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                   std::chrono::steady_clock::now() - started)
                   .count();
  return core::Result<std::string>::ok(std::move(body));
}

}  // namespace

core::Result<FetchOutcome> fetch_tencent_quotes(const std::vector<std::string>& symbols) {
  if (symbols.empty()) {
    return core::Result<FetchOutcome>::fail(core::make_error(
        core::Status::invalid_argument, "symbols 不得为空", __FILE__, __LINE__));
  }
  std::string query = "q=";
  for (std::size_t i = 0; i < symbols.size(); ++i) {
    if (i != 0) query += ',';
    query += symbols[i];
  }
  const std::wstring path = L"/" + widen_ascii(query);

  std::int64_t latency_ms = 0;
  auto payload = detail::http_get(L"qt.gtimg.cn", path, latency_ms);
  if (!payload.has_value()) {
    return core::Result<FetchOutcome>::fail(payload.error());
  }
  auto parsed = parse_tencent_quotes(*payload);
  if (!parsed.has_value()) {
    return core::Result<FetchOutcome>::fail(parsed.error());
  }

  FetchOutcome outcome;
  outcome.quotes = std::move(*parsed);
  outcome.latency_ms = latency_ms;
  return core::Result<FetchOutcome>::ok(std::move(outcome));
}

Backoff::Backoff(std::int64_t base_ms, std::int64_t max_ms)
    : base_ms_(base_ms), max_ms_(max_ms) {}

std::int64_t Backoff::on_failure() noexcept {
  ++failures_;
  std::int64_t delay = base_ms_;
  for (int i = 1; i < failures_ && delay < max_ms_; ++i) {
    delay *= 2;
  }
  return std::min(delay, max_ms_);
}

void Backoff::on_success() noexcept { failures_ = 0; }

}  // namespace qft::market
