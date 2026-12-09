// 运行期不变量守卫的单测。
//
// 守卫的三条原则每条都要有判据：
//   1. 绝不 abort —— 违反后进程必须还活着，调用继续执行；
//   2. 留下可检索的证据 —— 有 tag、有文件行号、有全局单调序号；
//   3. 由上层决定停摆 —— 守卫只置标志，不自己决定退出码。
#include <qft/core/guard.hpp>

#include <gtest/gtest.h>

#include <string>
#include <vector>

namespace {

TEST(Guard, ViolationIsRecordedWithTagAndLocation) {
  qft::core::reset_guard_state();
  EXPECT_FALSE(qft::core::guard_degraded());
  EXPECT_EQ(qft::core::guard_violation_count(), 0U);

  qft::core::report_guard_violation("cancel_on_terminal", "order=1", __FILE__, 42);

  EXPECT_TRUE(qft::core::guard_degraded());
  EXPECT_EQ(qft::core::guard_violation_count(), 1U);
  const auto records = qft::core::guard_violations();
  ASSERT_EQ(records.size(), 1U);
  EXPECT_EQ(records.front().tag, "cancel_on_terminal");
  EXPECT_EQ(records.front().detail, "order=1");
  EXPECT_EQ(records.front().line, 42);
  EXPECT_EQ(records.front().seq, 1U);
  EXPECT_NE(std::string{records.front().file}.find("test_guard"), std::string::npos);
}

// 违反之后代码必须继续跑：守卫不是 assert，更不是 abort。
//
// 这是守卫机制的元不变量（tag = must_not_abort）：其余守卫的"留证"价值都以
// "进程还活着"为前提——一次 abort 就把现场带走了，日志也不会落盘。
// 命名与 scripts/invariants.txt 的 test 字段对应，校验脚本按 Guard. 前缀
// 认定这是触发用例，要求四断言齐全。
TEST(Guard, must_not_abort_Fires) {
  qft::core::reset_guard_state();
  bool reached_end = false;
  QFT_ENSURE_MSG(false, "must_not_abort", "detail");
  reached_end = true;

  // 1) 记录数 +1；2) tag 精确匹配；3) degraded 变 true；4) 执行继续到下一行。
  EXPECT_EQ(qft::core::guard_violation_count(), 1U)
      << "守卫未记录：可能被编译器当成不可达分支折叠了";
  EXPECT_TRUE(qft::core::guard_degraded());
  const auto records = qft::core::guard_violations();
  ASSERT_EQ(records.size(), 1U);
  EXPECT_EQ(records.front().tag, "must_not_abort");
  EXPECT_TRUE(reached_end) << "守卫违反了必须继续执行，不得中断进程";
}

TEST(Guard, EnsurePassesWithoutRecording) {
  qft::core::reset_guard_state();
  QFT_ENSURE(true, "never_fires");
  EXPECT_EQ(qft::core::guard_violation_count(), 0U);
  EXPECT_FALSE(qft::core::guard_degraded());
}

// 序号全局单调：多次违反要能按顺序还原现场。
TEST(Guard, SequenceNumbersAreMonotonic) {
  qft::core::reset_guard_state();
  for (int i = 0; i < 5; ++i) {
    qft::core::report_guard_violation("tag", "detail", __FILE__, i);
  }
  EXPECT_EQ(qft::core::guard_violation_count(), 5U);
  const auto records = qft::core::guard_violations();
  ASSERT_EQ(records.size(), 5U);
  for (std::size_t i = 0; i < records.size(); ++i) {
    EXPECT_EQ(records[i].seq, static_cast<std::uint64_t>(i) + 1);
  }
}

// 记录条数有上限：进程要跑 7x24，不能让记录无限增长。
TEST(Guard, RetainedRecordsAreBounded) {
  qft::core::reset_guard_state();
  for (int i = 0; i < 500; ++i) {
    qft::core::report_guard_violation("flood", "detail", __FILE__, i);
  }
  EXPECT_EQ(qft::core::guard_violation_count(), 500U);
  EXPECT_LE(qft::core::guard_violations().size(), 64U);
}

}  // namespace
