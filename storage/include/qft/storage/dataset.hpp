#pragma once

#include "qft/storage/bar_store.hpp"

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace qft::storage {

struct SnapshotFile {
  std::string path;      // 相对 data_root 的规范路径（正斜杠）
  std::int64_t rows = 0; // 行数
  std::string sha256;    // 文件字节的 SHA-256（64 位小写 hex）
};

struct DataSnapshot {
  std::string id;        // 内容寻址：规范化 JSON 的 SHA-256 前 12 位
  std::int64_t rows = 0; // 总行数
  std::vector<SnapshotFile> files;
  int schema_version = 1;

  [[nodiscard]] std::string to_json() const;  // 规范化 JSON（稳定排序、无空白）
};

struct SnapshotOptions {
  std::filesystem::path data_root;
  std::string timeframe = "1m";
  std::string exchange;  // 为空则纳入所有交易所
};

struct ExportOptions {
  std::filesystem::path data_root;
  std::filesystem::path out_file;
  std::string timeframe = "1m";
  std::string exchange;
  std::string symbol;
  TimestampNs from_ns = 0;
  TimestampNs to_ns = 0;
};

// 计算数据湖快照：对每个 parquet 文件算行数与字节 SHA-256，
// 生成规范化 JSON 并以 SHA-256 前 12 位作为内容寻址 id。
// 同一批文件无论顺序、无论时间点，得到的 id 都相同。
[[nodiscard]] qft::core::Result<DataSnapshot> make_snapshot(const SnapshotOptions& options);

// 用 DuckDB 把匹配的数据导出为单个 Parquet，支持 symbol / 时间范围过滤。
[[nodiscard]] qft::core::Result<std::int64_t> export_bars(const ExportOptions& options);

}  // namespace qft::storage
