#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include "qft/archive/archive.hpp"
#include "qft/market/tencent_quote.hpp"
#include "qft/strategy/ma_cross.hpp"
#include "qft/strategy/sandbox.hpp"

using namespace qft;

namespace {

namespace fs = std::filesystem;

fs::path fresh_dir(const std::string& name) {
  static std::atomic<int> seq{0};
  const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
  return fs::current_path() / "build" / "unit_tmp" /
         (name + "_" + std::to_string(stamp) + "_" + std::to_string(++seq));
}

std::vector<market::Quote> fixture_quotes() {
  std::ifstream in("tests/data/ma_cross_65min.txt", std::ios::binary);
  const std::string payload((std::istreambuf_iterator<char>(in)),
                            std::istreambuf_iterator<char>());
  auto parsed = market::parse_tencent_quotes(payload);
  EXPECT_TRUE(parsed.has_value()) << parsed.error().message;
  return parsed.has_value() ? *parsed : std::vector<market::Quote>{};
}

strategy::RunResult run_fixture(const std::vector<market::Quote>& quotes,
                                std::int64_t slippage_bps = 2, std::int64_t fee_bps = 3) {
  strategy::MaCrossStrategy strategy;
  const auto params = strategy.schema().validate({});
  EXPECT_TRUE(params.has_value());
  strategy::RunConfig cfg;
  cfg.initial_cash = core::Money{core::Decimal::parse("10000000.00").value()};
  cfg.assumptions.slippage_bps = slippage_bps;
  cfg.assumptions.fee_bps = fee_bps;
  cfg.timeframe = market::Timeframe::m1;
  strategy::SandboxRunner runner(cfg, strategy, *params);
  EXPECT_TRUE(runner.start().has_value());
  for (const auto& q : quotes) EXPECT_TRUE(runner.on_quote(q).has_value());
  EXPECT_TRUE(runner.stop().has_value());
  return runner.result();
}

archive::ExperimentMeta meta_for(const strategy::MaCrossStrategy& strategy,
                                 std::int64_t slippage_bps = 2, std::int64_t fee_bps = 3) {
  archive::ExperimentMeta meta;
  meta.model = std::string(strategy.name());
  meta.model_version = std::string(strategy.version());
  meta.params = {{"fast", "5"}, {"slow", "20"}, {"lots", "100"}};
  meta.initial_cash = core::Money{core::Decimal::parse("10000000.00").value()};
  meta.assumptions.slippage_bps = slippage_bps;
  meta.assumptions.fee_bps = fee_bps;
  meta.timeframe = market::Timeframe::m1;
  meta.symbols = {"sh600519"};
  return meta;
}

}  // namespace

TEST(ExperimentArchive, PersistsAndRetrievesFullDecisionChain) {
  const auto quotes = fixture_quotes();
  ASSERT_EQ(quotes.size(), 65u);
  const auto run = run_fixture(quotes);
  ASSERT_EQ(run.decisions.size(), 2u);
  ASSERT_EQ(run.fills.size(), 2u);
  ASSERT_EQ(run.samples.size(), 1u);
  ASSERT_EQ(run.decision_inputs.size(), 2u);

  const auto root = fresh_dir("archive_chain");
  archive::ExperimentArchive archive(root.string());
  strategy::MaCrossStrategy strategy;
  const auto stored = archive.save(meta_for(strategy), quotes, run);
  ASSERT_TRUE(stored.has_value()) << stored.error().message;
  EXPECT_EQ(stored->experiment_id.size(), 16u);
  EXPECT_EQ(stored->comparability_key.size(), 16u);
  EXPECT_EQ(stored->data_fingerprint.size(), 64u);
  EXPECT_EQ(stored->run_fingerprint, run.fingerprint());

  const fs::path dir(stored->dir);
  for (const char* name : {"experiment.json", "quotes.jsonl", "decisions.jsonl", "fills.jsonl",
                           "samples.jsonl", "rejections.jsonl", "trades.csv", "metrics.json",
                           "quality_report.json", "model_state.txt"}) {
    EXPECT_TRUE(fs::exists(dir / name)) << name;
  }
  const auto quality = archive.experiment_json("x");
  EXPECT_FALSE(quality.has_value());
  std::ifstream qin(dir / "quality_report.json", std::ios::binary);
  const std::string qtext((std::istreambuf_iterator<char>(qin)), std::istreambuf_iterator<char>());
  EXPECT_NE(qtext.find("\"flag_counts\":{"), std::string::npos);
  EXPECT_NE(qtext.find("\"zero_volume\":0"), std::string::npos);

  // 导出与备份：完整复制实验档案，不改变源文件。
  const auto export_root = fresh_dir("archive_export");
  const auto exported = archive.export_experiment(stored->experiment_id, export_root.string());
  ASSERT_TRUE(exported.has_value()) << exported.error().message;
  EXPECT_TRUE(fs::exists(fs::path(*exported) / "decisions" / "D-1.json"));
  const auto export_again = archive.export_experiment("not-exist", export_root.string());
  EXPECT_FALSE(export_again.has_value());

  const auto backup_root = fresh_dir("archive_backup");
  const auto backed = archive.backup(backup_root.string());
  ASSERT_TRUE(backed.has_value()) << backed.error().message;
  EXPECT_GT(*backed, 0u);
  EXPECT_TRUE(fs::exists(backup_root / "experiments" / stored->experiment_id / "experiment.json"));
  const auto second_backup = archive.backup(backup_root.string());
  ASSERT_TRUE(second_backup.has_value());
  EXPECT_EQ(*second_backup, 0u);

  const auto experiment = archive.experiment_json(stored->experiment_id);
  ASSERT_TRUE(experiment.has_value()) << experiment.error().message;
  EXPECT_NE(experiment->find("\"experiment_id\":\"" + stored->experiment_id + "\""),
            std::string::npos);
  EXPECT_NE(experiment->find(stored->comparability_key), std::string::npos);
  EXPECT_NE(experiment->find("\"initial_cash\":\"10000000.00000000\""), std::string::npos);
  EXPECT_NE(experiment->find("\"slippage_bps\":2"), std::string::npos);

  const auto first = archive.decision_json(stored->experiment_id, "D-1");
  ASSERT_TRUE(first.has_value()) << first.error().message;
  EXPECT_NE(first->find("\"price_evidence\""), std::string::npos);
  EXPECT_NE(first->find("\"input_bars\":[{"), std::string::npos);
  EXPECT_NE(first->find("\"status\":\"filled\""), std::string::npos);
  EXPECT_NE(first->find("\"fill\":{\"ts\":"), std::string::npos);
  EXPECT_NE(first->find("\"model_version\":\"ma-cross@1+"), std::string::npos);
  EXPECT_NE(first->find("\"assumptions\":{\"slippage_bps\":2,\"fee_bps\":3"), std::string::npos);

  const auto second = archive.decision_json(stored->experiment_id, "D-2");
  ASSERT_TRUE(second.has_value());
  EXPECT_NE(second->find("\"sample_id\":\"S-1\""), std::string::npos);
  EXPECT_NE(second->find("\"action\":\"EXIT\""), std::string::npos);

  const auto trades = archive.experiment_json("not-exist");
  EXPECT_FALSE(trades.has_value());
}

TEST(ExperimentArchive, ChangingAssumptionsChangesResultAndComparability) {
  const auto quotes = fixture_quotes();
  strategy::MaCrossStrategy strategy;

  const auto base_run = run_fixture(quotes, 2, 3);
  const auto wide_run = run_fixture(quotes, 20, 3);
  ASSERT_EQ(base_run.fills.size(), 2u);
  ASSERT_EQ(wide_run.fills.size(), 2u);
  ASSERT_FALSE(base_run.fills.empty());
  EXPECT_NE(base_run.fills[0].price.v.raw(), wide_run.fills[0].price.v.raw());
  EXPECT_NE(base_run.final_equity.v.raw(), wide_run.final_equity.v.raw());

  const auto root = fresh_dir("archive_assumptions");
  archive::ExperimentArchive archive(root.string());
  const auto a = archive.save(meta_for(strategy, 2, 3), quotes, base_run);
  const auto b = archive.save(meta_for(strategy, 20, 3), quotes, wide_run);
  ASSERT_TRUE(a.has_value());
  ASSERT_TRUE(b.has_value());
  EXPECT_NE(a->comparability_key, b->comparability_key) << "成交假设不同必须标为不可直接比较";
  EXPECT_NE(a->experiment_id, b->experiment_id);

  const auto b_json = archive.experiment_json(b->experiment_id);
  ASSERT_TRUE(b_json.has_value());
  EXPECT_NE(b_json->find("\"slippage_bps\":20"), std::string::npos);
  EXPECT_NE(b_json->find("\"comparability_key\":\"" + b->comparability_key + "\""),
            std::string::npos);

  // 相同假设、相同数据再跑一次：可比性键相同。
  const auto base_again = run_fixture(quotes, 2, 3);
  const auto a2 = archive.save(meta_for(strategy, 2, 3), quotes, base_again);
  ASSERT_TRUE(a2.has_value());
  EXPECT_EQ(a->comparability_key, a2->comparability_key);
  EXPECT_EQ(a->experiment_id, a2->experiment_id);
}

TEST(ExperimentArchive, SameInputsProduceIdenticalArchive) {
  const auto quotes = fixture_quotes();
  const auto run = run_fixture(quotes);
  strategy::MaCrossStrategy strategy;

  const auto root_a = fresh_dir("archive_a");
  const auto root_b = fresh_dir("archive_b");
  archive::ExperimentArchive a(root_a.string());
  archive::ExperimentArchive b(root_b.string());
  const auto sa = a.save(meta_for(strategy), quotes, run);
  const auto sb = b.save(meta_for(strategy), quotes, run);
  ASSERT_TRUE(sa.has_value());
  ASSERT_TRUE(sb.has_value());
  EXPECT_EQ(sa->experiment_id, sb->experiment_id);
  EXPECT_EQ(sa->comparability_key, sb->comparability_key);

  for (const char* name : {"experiment.json", "quotes.jsonl", "decisions.jsonl", "fills.jsonl",
                           "samples.jsonl", "rejections.jsonl", "trades.csv", "metrics.json"}) {
    std::ifstream fa(fs::path(sa->dir) / name, std::ios::binary);
    std::ifstream fb(fs::path(sb->dir) / name, std::ios::binary);
    const std::string ca((std::istreambuf_iterator<char>(fa)), std::istreambuf_iterator<char>());
    const std::string cb((std::istreambuf_iterator<char>(fb)), std::istreambuf_iterator<char>());
    EXPECT_EQ(ca, cb) << name;
  }
}

TEST(ExperimentArchive, TradingRulesAreDisclosedAndChangeComparabilityKey) {
  const auto quotes = fixture_quotes();
  const auto run = run_fixture(quotes);
  strategy::MaCrossStrategy strategy;

  archive::ExperimentArchive archive_a(fresh_dir("archive_rules_a").string());
  archive::ExperimentArchive archive_b(fresh_dir("archive_rules_b").string());
  const auto plain = archive_a.save(meta_for(strategy), quotes, run);
  ASSERT_TRUE(plain.has_value()) << plain.error().message;

  auto with_rules = meta_for(strategy);
  with_rules.assumptions.rules.enforce_lot_size = true;
  with_rules.assumptions.rules.t_plus_one = true;
  with_rules.assumptions.rules.price_limit = true;
  const auto ruled = archive_b.save(with_rules, quotes, run);
  ASSERT_TRUE(ruled.has_value()) << ruled.error().message;

  EXPECT_NE(plain->comparability_key, ruled->comparability_key);
  const auto json = archive_b.experiment_json(ruled->experiment_id);
  ASSERT_TRUE(json.has_value());
  EXPECT_NE(json->find("\"rules\":{\"enforce_lot_size\":true"), std::string::npos);
  EXPECT_NE(json->find("\"lot_size\":100"), std::string::npos);
  EXPECT_NE(json->find("\"t_plus_one\":true"), std::string::npos);
  EXPECT_NE(json->find("\"price_limit\":true"), std::string::npos);
}
