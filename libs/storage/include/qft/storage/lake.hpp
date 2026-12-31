#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "qft/core/result.hpp"
#include "qft/market/types.hpp"

namespace qft::storage {

struct Partition {
  std::string path;   // 相对湖根目录的 generic 路径
  std::string sha256; // 分片内容指纹
  std::size_t rows{0};
};

struct Snapshot {
  std::string id;          // 指纹前 16 位
  std::string fingerprint; // 全部 Parquet 分片按路径排序聚合的 SHA-256
  std::size_t files{0};
  std::int64_t rows{0};
};

// 不可变 Parquet 数据湖：写入走「临时文件 → 原子 rename」，分片内容寻址且幂等；
// 查询用进程内内存 DuckDB 只读 read_parquet，不创建持久化 .duckdb 主库。
class ParquetLake {
 public:
  explicit ParquetLake(std::string root);

  [[nodiscard]] const std::string& root() const noexcept { return root_; }

  [[nodiscard]] core::Result<Partition> write_quotes(const std::vector<market::Quote>& quotes);
  [[nodiscard]] core::Result<std::vector<market::Quote>> read_quotes() const;

  [[nodiscard]] core::Result<std::string> fingerprint() const;
  [[nodiscard]] core::Result<Snapshot> snapshot() const;

  // 崩溃恢复：删除写入中断留下的临时分片（*.tmp*），返回清理数量；完整分片不受影响。
  [[nodiscard]] std::size_t prune_incomplete() const;
  // 完整分片相对路径（已排除临时分片），按路径排序。
  [[nodiscard]] std::vector<std::string> shards() const;

 private:
  [[nodiscard]] std::vector<std::string> list_parquets() const;

  std::string root_;
};

}  // namespace qft::storage
