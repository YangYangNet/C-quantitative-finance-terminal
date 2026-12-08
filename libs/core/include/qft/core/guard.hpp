#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

// 运行期不变量守卫：Release 常开的廉价检查。
//
// 为什么需要它：本项目只编 Release（ADR-035），Debug 构建已删除，assert()
// 在生产里不存在。而"顺序错""状态回退"这类问题恰恰是偶发的——
// 没有守卫就只能靠"读代码读出来"或"线上踩到一次"才能发现。
//
// 三条原则（缺一条就失去意义）：
//   1. 绝不 abort：交易进程不能因为一次检查失败就死掉，死了就没有现场了；
//   2. 留下可检索的证据：带 tag 的结构化一行，tag 是稳定字符串，线上能 grep；
//   3. 由上层决定停摆：守卫只置 degraded 标志，"要不要安全停摆"是上层的决定。
//
// 代价：一次分支判断。违反时才付记录与输出的钱。
namespace qft::core {

// 一次违规的记录。保留最近若干条，供上层在退出前打印现场。
struct GuardViolation {
  std::string tag;     // 稳定标签，如 "cancel_on_terminal"
  std::string detail;  // 可选的补充说明
  const char* file;    // 触发点
  int line{0};
  std::uint64_t seq{0};  // 第几次违规（全局单调）
};

// 记录一次违规：写一行结构化日志 + 累计计数 + 置 degraded。
// 绝不抛异常、绝不 abort——进程要活着把现场带出去。
void report_guard_violation(std::string_view tag, std::string_view detail, const char* file,
                            int line) noexcept;

// 累计违规次数（进程内所有线程的总和）。
[[nodiscard]] std::uint64_t guard_violation_count() noexcept;

// 是否发生过违规。上层据此决定是否安全停摆。
[[nodiscard]] bool guard_degraded() noexcept;

// 最近若干条违规记录（按发生顺序）。
[[nodiscard]] std::vector<GuardViolation> guard_violations();

// 清空计数与记录。仅供测试使用——生产代码不该调用。
void reset_guard_state() noexcept;

}  // namespace qft::core

// 不变量守卫：条件不成立时记录带 tag 的违规（不中断进程）。
//
// ⚠ 条件必须是"运行时才可能为假"的值，不能写死 false：
//   if (false) { report(); } 会被编译器当成不可达分支直接删掉，
//   守卫就永远不会触发——那等于没有守卫。同理 QFT_ENSURE_MSG(false, ...)
//   里的 false 也会被优化掉，务必传一个运行时变量。
#define QFT_ENSURE(cond, tag)                                                    \
  do {                                                                            \
    if (!(cond)) {                                                                \
      ::qft::core::report_guard_violation((tag), "", __FILE__, __LINE__);         \
    }                                                                             \
  } while (false)

// 带补充说明的版本。
#define QFT_ENSURE_MSG(cond, tag, detail)                                        \
  do {                                                                            \
    if (!(cond)) {                                                                \
      ::qft::core::report_guard_violation((tag), (detail), __FILE__, __LINE__);   \
    }                                                                             \
  } while (false)
