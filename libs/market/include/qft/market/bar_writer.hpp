#pragma once

#include <qft/storage/bar_store.hpp>

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

// 把实时聚合出的 bar 写回数据湖，走与 CSV/Parquet 导入完全相同的
// staging + anti-join + Hive 分区流程，保证"实时与回测同构"。
namespace qft::market {

struct LiveBarWriteOptions {
  std::filesystem::path data_root;
  std::filesystem::path staging_parquet;  // 临时标准 bars Parquet（12 列）
  std::string timeframe = "1m";
  std::string exchange = "BINANCE";
};

// 写 bars 到数据湖；返回导入统计（重复 bar 会被幂等跳过并计入 duplicates）。
[[nodiscard]] qft::core::Result<qft::storage::ImportStats> write_live_bars(
    const std::vector<qft::storage::BarRow>& bars, const LiveBarWriteOptions& options);

struct CompactStats {
  std::size_t input_files = 0;
  std::size_t output_files = 0;
  std::size_t rows = 0;
};

// 把实时分区（<data_root>/bars/tf=../exchange=../year=..）里同一天的多个
// part-*.parquet 合并为 part-YYYY-MM-DD.parquet，抑制每天 1440 个小文件。
// 幂等：已合并文件也作为输入，按 (symbol, ts) 去重；重复执行不产生重复行，
// 同一天追加新分片后再次执行也不会丢掉旧行。
[[nodiscard]] qft::core::Result<CompactStats> compact_live_bars(
    const std::filesystem::path& data_root, const std::string& timeframe,
    const std::string& exchange);

}  // namespace qft::market
