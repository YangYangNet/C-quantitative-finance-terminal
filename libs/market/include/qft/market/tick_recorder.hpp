#pragma once

#include <qft/market/market_data_port.hpp>

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <vector>

namespace qft::market {

// 把 IO 线程送来的 tick 批量写成 Parquet。DuckDB 的 COPY 不能追加到同一个
// Parquet 文件，因此先写 part-*.parquet，finish() 时合并成目标文件。
// schema: ts BIGINT, symbol VARCHAR, bid_price BIGINT, bid_qty BIGINT,
//         ask_price BIGINT, ask_qty BIGINT（价格/数量均为 1e-8 定点 raw）。
class TickRecorder {
 public:
  TickRecorder(std::filesystem::path file, std::size_t batch_size = 4096);
  ~TickRecorder();

  TickRecorder(const TickRecorder&) = delete;
  TickRecorder& operator=(const TickRecorder&) = delete;

  qft::core::Result<void> append(const MarketTick& tick);
  qft::core::Result<void> flush();
  qft::core::Result<void> finish();
  [[nodiscard]] std::uint64_t written() const noexcept { return written_; }

 private:
  std::filesystem::path file_;
  std::filesystem::path parts_dir_;
  std::size_t batch_size_ = 4096;
  std::vector<MarketTick> buffer_;
  std::vector<std::filesystem::path> parts_;
  std::uint64_t written_ = 0;
  bool finished_ = false;
};

struct TickVerifyReport {
  std::uint64_t rows = 0;
  std::int64_t min_ts = 0;
  std::int64_t max_ts = 0;
  std::uint64_t null_violations = 0;
  std::uint64_t crossed_violations = 0;
  std::uint64_t duplicate_violations = 0;  // 严格 ts < prev（回退/乱序）
  std::uint64_t duplicate_ts = 0;          // ts == prev（毫秒分辨率下的同一时刻，不判失败）

  [[nodiscard]] bool ok() const noexcept {
    return rows > 0 && null_violations == 0 && crossed_violations == 0 &&
           duplicate_violations == 0;
  }
};

// 把中断录制留下的 part-*.parquet 合并成单个文件（与 TickRecorder::finish() 同 schema）。
[[nodiscard]] qft::core::Result<void> merge_tick_parts(const std::string& glob,
                                                       const std::filesystem::path& output);

[[nodiscard]] qft::core::Result<TickVerifyReport> verify_ticks(
    const std::filesystem::path& file, const std::string& symbol = {});

}  // namespace qft::market
