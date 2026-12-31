#pragma once

#include <map>
#include <string>
#include <string_view>
#include <vector>

#include "qft/core/result.hpp"
#include "qft/core/types.hpp"
#include "qft/engine/types.hpp"
#include "qft/market/types.hpp"
#include "qft/strategy/sandbox.hpp"

namespace qft::archive {

// 一轮实验的输入元数据；与运行结果一起写入不可变实验档案。
struct ExperimentMeta {
  std::string model;
  std::string model_version;
  std::map<std::string, std::string> params;
  core::Money initial_cash{};
  engine::FillAssumptions assumptions{};
  market::Timeframe timeframe{market::Timeframe::m1};
  std::vector<std::string> symbols;
  std::string lake_fingerprint;  // 可选：绑定 Parquet 湖目录指纹
};

struct StoredExperiment {
  std::string experiment_id;
  std::string comparability_key;
  std::string data_fingerprint;
  std::string run_fingerprint;
  std::string dir;
};

// 不可变实验档案：一次性写入 quotes/decisions/fills/samples/rejections 与指标，
// 支持按 experiment_id / decision_id 只读检索。写入采用「临时文件 → 原子 rename」。
class ExperimentArchive {
 public:
  explicit ExperimentArchive(std::string root);

  [[nodiscard]] const std::string& root() const noexcept { return root_; }

  [[nodiscard]] core::Result<StoredExperiment> save(
      const ExperimentMeta& meta, const std::vector<market::Quote>& quotes,
      const strategy::RunResult& run) const;

  [[nodiscard]] core::Result<std::string> experiment_json(const std::string& experiment_id) const;
  [[nodiscard]] core::Result<std::string> decision_json(const std::string& experiment_id,
                                                        const std::string& decision_id) const;
  // 导出单轮实验档案到 <target_root>/<experiment_id>/（完整复制，包含决策单笔记录）。
  [[nodiscard]] core::Result<std::string> export_experiment(const std::string& experiment_id,
                                                            const std::string& target_root) const;
  // 备份全部实验档案到 <out_dir>/experiments/，已存在的文件跳过，返回复制的文件数。
  [[nodiscard]] core::Result<std::size_t> backup(const std::string& out_dir) const;

 private:
  std::string root_;
};

[[nodiscard]] std::string timeframe_name(market::Timeframe tf);
[[nodiscard]] std::string decimal8(core::Decimal value);
[[nodiscard]] std::string experiment_dir(const std::string& root, const std::string& experiment_id);

}  // namespace qft::archive
