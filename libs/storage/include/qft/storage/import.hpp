#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include "qft/core/result.hpp"
#include "qft/market/instrument.hpp"
#include "qft/market/types.hpp"
#include "qft/storage/lake.hpp"

namespace qft::storage {

struct ImportError {
  std::size_t line{0};
  std::string message;
};

// 导入报告：行数、时间范围、质量统计、错误行号与分片位置。
struct ImportReport {
  std::string source;
  std::string format;  // csv / parquet
  std::string file_sha256;
  std::size_t lines_total{0};
  std::size_t accepted{0};
  std::size_t rejected{0};
  std::int64_t from_ts{0};
  std::int64_t to_ts{0};
  std::map<std::string, int> flag_counts;
  std::vector<std::string> symbols;
  std::vector<ImportError> errors;
  std::vector<std::string> partitions;
  std::string report_path;
};

struct ImportOptions {
  // 覆盖自动表头映射：规范化字段名 -> 源表头名。
  std::map<std::string, std::string> column_map;
  // 报告目录；空则写到 <湖根>/reports。
  std::string report_dir;
  bool write_report{true};
  // 提供时逐行校验合约元数据，缺失则明确失败（不猜默认值）。
  const market::InstrumentRegistry* instruments{nullptr};
};

// 历史行情导入：CSV / Parquet，常见表头自动识别，非法行列出行号，重复导入幂等。
[[nodiscard]] core::Result<ImportReport> import_csv(const std::string& path, ParquetLake& lake,
                                                    const ImportOptions& options = {});
[[nodiscard]] core::Result<ImportReport> import_parquet(const std::string& path, ParquetLake& lake,
                                                        const ImportOptions& options = {});
[[nodiscard]] std::string import_report_json(const ImportReport& report);

}  // namespace qft::storage
