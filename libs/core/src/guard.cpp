#include "qft/core/guard.hpp"

#include "qft/core/log.hpp"

#include <atomic>
#include <cstdio>
#include <mutex>
#include <string>

namespace qft::core {

namespace {

// 违规计数用原子量：守卫可能从多个线程触发（交易线程 + 工作线程）。
std::atomic<std::uint64_t> g_violation_count{0};
std::atomic<std::uint64_t> g_violation_seq{0};

// 违规记录用互斥量保护：条数少、只在违规时进临界区。
std::mutex g_violation_mu;
std::vector<GuardViolation> g_violations;

// 只保留最近这些条：进程要跑 7x24，不能让记录无限增长。
constexpr std::size_t kMaxRetained = 64;

}  // namespace

void report_guard_violation(std::string_view tag, std::string_view detail, const char* file,
                            int line) noexcept {
  const std::uint64_t seq = g_violation_seq.fetch_add(1, std::memory_order_relaxed) + 1;
  g_violation_count.fetch_add(1, std::memory_order_relaxed);

  {
    std::lock_guard<std::mutex> lock(g_violation_mu);
    g_violations.push_back(GuardViolation{std::string{tag}, std::string{detail}, file, line, seq});
    if (g_violations.size() > kMaxRetained) {
      g_violations.erase(g_violations.begin());
    }
  }

  // 结构化单行：tag 是稳定字符串，线上可以直接 grep。
  // 同时写 stderr 与日志文件——stderr 一定在（进程可能没初始化 spdlog），
  // 日志文件在初始化了 logger 时才有。
  char line_buffer[512];
  const int written = std::snprintf(line_buffer, sizeof(line_buffer),
                                    "[guard] tag=%s seq=%llu file=%s:%d detail=%s",
                                    std::string{tag}.c_str(),
                                    static_cast<unsigned long long>(seq), file, line,
                                    std::string{detail}.c_str());
  if (written > 0) {
    std::fputs(line_buffer, stderr);
    std::fputc('\n', stderr);
    std::fflush(stderr);
  }
  log_error(line_buffer);
}

std::uint64_t guard_violation_count() noexcept {
  return g_violation_count.load(std::memory_order_relaxed);
}

bool guard_degraded() noexcept { return guard_violation_count() > 0; }

std::vector<GuardViolation> guard_violations() {
  std::lock_guard<std::mutex> lock(g_violation_mu);
  return g_violations;
}

void reset_guard_state() noexcept {
  g_violation_count.store(0, std::memory_order_relaxed);
  g_violation_seq.store(0, std::memory_order_relaxed);
  std::lock_guard<std::mutex> lock(g_violation_mu);
  g_violations.clear();
}

}  // namespace qft::core
