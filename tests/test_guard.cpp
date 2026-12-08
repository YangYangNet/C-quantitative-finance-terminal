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
TEST(Guard, ViolationDoesNotInterruptExecution) {
  qft::core::reset_guard_state();
  bool reached_end = false;
  QFT_ENSURE_MSG(false, "must_not_abort", "detail");
  reached_end = true;
  EXPECT_TRUE(reached_end);
  EXPECT_EQ(qft::core::guard_violation_count(), 1U);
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
