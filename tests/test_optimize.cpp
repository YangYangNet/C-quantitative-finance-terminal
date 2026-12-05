#include "../apps/cli/optimize_selection.hpp"

#include <gtest/gtest.h>

using qft::cli::OptimizeCandidate;
using qft::cli::prefer_candidate;

namespace {

OptimizeCandidate candidate(qft::engine::EndReason reason, std::size_t bars, double score,
                            std::int64_t fast = 5, std::int64_t slow = 20) {
  return OptimizeCandidate{.fast = fast,
                           .slow = slow,
                           .ret = score < 0 ? -1.0 : score,
                           .drawdown = 1.0,
                           .score = score,
                           .ended_reason = reason,
                           .bars_processed = bars,
                           .termination_bar = bars};
}

TEST(OptimizeSelection, NormalCandidateOutranksBankruptEvenWithLowerScore) {
  const auto normal = candidate(qft::engine::EndReason::EndOfFeed, 1000, -0.5);
  const auto bankrupt = candidate(qft::engine::EndReason::InsufficientCash, 900, -2.0, 3, 60);
  EXPECT_TRUE(prefer_candidate(normal, bankrupt));
  EXPECT_FALSE(prefer_candidate(bankrupt, normal));
}

TEST(OptimizeSelection, BankruptCandidatesSurviveFilteringAndRankBySurvival) {
  const auto bankrupt = candidate(qft::engine::EndReason::InsufficientCash, 900, -2.0);
  EXPECT_TRUE(qft::cli::is_bankrupt(bankrupt));
  EXPECT_FALSE(qft::cli::is_hard_error(bankrupt.ended_reason));
  // 同为 insufficient_cash：活得更久的排前面，而不是按 -1.0/-1.0 随便挑。
  const auto shorter = candidate(qft::engine::EndReason::InsufficientCash, 300, -2.0, 8, 30);
  EXPECT_TRUE(prefer_candidate(bankrupt, shorter));
}

TEST(OptimizeSelection, SameSurvivalBreaksTieByScore) {
  const auto a = candidate(qft::engine::EndReason::InsufficientCash, 500, -1.95, 4, 25);
  const auto b = candidate(qft::engine::EndReason::InsufficientCash, 500, -1.99, 6, 40);
  EXPECT_TRUE(prefer_candidate(a, b));
  EXPECT_FALSE(prefer_candidate(b, a));
}

TEST(OptimizeSelection, ArithmeticAndLookaheadAreHardErrors) {
  EXPECT_TRUE(qft::cli::is_hard_error(qft::engine::EndReason::ArithmeticSaturated));
  EXPECT_TRUE(qft::cli::is_hard_error(qft::engine::EndReason::LookaheadViolation));
  EXPECT_FALSE(qft::cli::is_hard_error(qft::engine::EndReason::EndOfFeed));
}

TEST(OptimizeSelection, EndReasonNamesMatchMetricsJson) {
  EXPECT_EQ(qft::cli::end_reason_name(qft::engine::EndReason::EndOfFeed), "end_of_feed");
  EXPECT_EQ(qft::cli::end_reason_name(qft::engine::EndReason::InsufficientCash),
            "insufficient_cash");
  EXPECT_EQ(qft::cli::end_reason_name(qft::engine::EndReason::LookaheadViolation),
            "lookahead_violation");
  EXPECT_EQ(qft::cli::end_reason_name(qft::engine::EndReason::ArithmeticSaturated),
            "arithmetic_saturated");
}

}  // namespace
