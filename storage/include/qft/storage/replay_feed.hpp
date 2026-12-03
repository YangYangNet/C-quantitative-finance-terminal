#pragma once

#include "qft/storage/bar_store.hpp"

#include <cstddef>
#include <vector>

namespace qft::storage {

struct ReplayOptions {
  std::filesystem::path data_root;
  std::string timeframe = "1m";
  std::string exchange;
  std::string symbol;
  TimestampNs from_ns = 0;
  TimestampNs to_ns = 0;
  std::size_t limit = 0;  // 0 表示不限
};

// 回放端口的 M1 实现：从 Parquet 数据湖按 ts 顺序读取 BarRow，逐条吐出。
// 后续回测引擎只依赖 next()，换成实时 feed 时接口不变。
class ReplayFeed {
 public:
  ReplayFeed() = default;

  [[nodiscard]] qft::core::Result<void> open(const ReplayOptions& options);
  [[nodiscard]] qft::core::Result<bool> next(BarRow& out);

  [[nodiscard]] std::size_t size() const noexcept { return bars_.size(); }
  [[nodiscard]] std::size_t emitted() const noexcept { return cursor_; }
  void close() noexcept;

 private:
  std::vector<BarRow> bars_;
  std::size_t cursor_ = 0;
};

}  // namespace qft::storage
