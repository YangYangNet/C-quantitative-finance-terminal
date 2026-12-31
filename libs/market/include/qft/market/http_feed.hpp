#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "qft/core/result.hpp"
#include "qft/market/types.hpp"

namespace qft::market {

namespace detail {
// 同步 HTTPS GET（WinHTTP）；供实时快照与历史 K 线共用。
[[nodiscard]] core::Result<std::string> http_get(const std::wstring& host, const std::wstring& path,
                                                 std::int64_t& latency_ms);
}  // namespace detail

struct FetchOutcome {
  std::vector<Quote> quotes;
  std::int64_t latency_ms{0};
};

// 公开 A 股实时快照抓取（腾讯 qt.gtimg.cn）；同步阻塞，供独立行情线程调用。
// 只取真实价格；异常与缺口交给 QualityGate，不在此处补价。
[[nodiscard]] core::Result<FetchOutcome> fetch_tencent_quotes(
    const std::vector<std::string>& symbols);

// 失败按固定上限指数退避，成功立即清零；不引入随机数，便于确定性测试。
class Backoff {
 public:
  explicit Backoff(std::int64_t base_ms = 1000, std::int64_t max_ms = 30000);

  [[nodiscard]] std::int64_t on_failure() noexcept;
  void on_success() noexcept;
  [[nodiscard]] int consecutive_failures() const noexcept { return failures_; }

 private:
  std::int64_t base_ms_;
  std::int64_t max_ms_;
  int failures_{0};
};

}  // namespace qft::market
