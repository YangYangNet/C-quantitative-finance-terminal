#pragma once

#include <qft/core/result.hpp>

#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace qft::storage {

// 全链路时间单位：UTC epoch 纳秒。与 docs/subsystems/storage.md 的 bars schema 对齐。
using TimestampNs = std::int64_t;

struct BarRow {
  TimestampNs ts{};
  TimestampNs close_ts{};
  std::string symbol;
  // 定点 1e-8，与 core::Decimal 的 raw 表示一致。
  std::int64_t open{};
  std::int64_t high{};
  std::int64_t low{};
  std::int64_t close{};
  std::int64_t settlement{};
  std::int64_t volume{};
  std::int64_t turnover{};
  std::int64_t open_interest{};
  std::int32_t bar_index{};
};

struct ImportOptions {
  std::filesystem::path csv_file;
  std::filesystem::path data_root;
  std::string timeframe = "1m";
  std::string exchange = "SHFE";
};

struct ImportStats {
  std::int64_t rows = 0;
  std::int64_t duplicates = 0;
  std::vector<std::filesystem::path> written;
};

struct VerifyOptions {
  std::filesystem::path data_root;
  std::string timeframe = "1m";
  std::string exchange;
  std::string symbol;
  std::int64_t expect_rows = -1;  // <0 表示不检查固定行数
  TimestampNs from_ns = 0;        // 0 表示不限下界
  TimestampNs to_ns = 0;          // 0 表示不限上界
};

struct BarVerification {
  std::int64_t rows = 0;
  TimestampNs min_ts = 0;
  TimestampNs max_ts = 0;
  std::int64_t high_low_violations = 0;   // high < low
  std::int64_t null_violations = 0;       // 关键列空值
  std::int64_t ohlc_violations = 0;       // open / close 落在 [low, high] 之外
  std::int64_t duplicate_violations = 0;  // (symbol, ts) 重复行数
  // 相邻 ts 间隔大于周期的行数。仅作报告指标：午休、夜盘断开、周末都会产生
  // 这种间隔，按物理时钟判定会把真实数据误判为失败。等交易日历落地后，
  // 再按交易时段做缺口判定；在此之前 ok() 不把它当异常。
  std::int64_t gap_violations = 0;

  [[nodiscard]] bool ok(std::int64_t expect_rows = -1) const noexcept {
    if (rows <= 0 || high_low_violations != 0 || null_violations != 0 ||
        ohlc_violations != 0 || duplicate_violations != 0) {
      return false;
    }
    return expect_rows < 0 || rows == expect_rows;
  }
};

// 支持：纯数字（13 位 epoch ms / 16 位 epoch us / 其余按 epoch ns）、
// ISO8601 `YYYY-MM-DD[T ]HH:MM:SS[.fraction][Z|±HH:MM]`。无时区后缀按 UTC。
[[nodiscard]] qft::core::Result<TimestampNs> parse_timestamp_ns(std::string_view text);
[[nodiscard]] std::string format_timestamp_ns(TimestampNs ts);

// CSV -> Hive 分区 Parquet：data_root/bars/tf=1m/exchange=SHFE/year=2026/*.parquet。
// 导入使用 staging 目录 + 原子改名；重复 (symbol, ts) 既在文件内去重，也与目标
// 分区已有数据做 anti-join，因此同一文件重复导入不会增加行数（幂等）。
// CSV 价格列是 1e-8 定点整数：3500.5 必须写成 350050000000。
[[nodiscard]] qft::core::Result<ImportStats> import_bars_csv(const ImportOptions& options);

struct ParquetImportOptions {
  std::filesystem::path parquet_file;  // 外部 Parquet（bars schema 或本项目的导出文件）
  std::filesystem::path data_root;
  std::string timeframe = "1m";
  std::string exchange = "SHFE";
};

// Parquet -> Hive 分区 Parquet：按 bars schema 显式选列，忽略源文件的 Hive 分区列；
// 复用 CSV 导入的 staging + 跨文件 anti-join 幂等提交流程。
[[nodiscard]] qft::core::Result<ImportStats> import_bars_parquet(
    const ParquetImportOptions& options);

// 用 DuckDB 对 Parquet 数据湖做只读质量校验：行数、时间范围、空值、
// high>=low、open/close 落在 [low,high]、(symbol,ts) 重复；相邻 ts 间隔
// 只作为 gap_violations 报告，不参与 ok() 判定（午休/夜盘/周末属正常）。
[[nodiscard]] qft::core::Result<BarVerification> verify_bars(const VerifyOptions& options);

struct CountBarsOptions {
  std::filesystem::path data_root;
  std::string timeframe = "1m";
  std::string exchange;
  std::string symbol;
};

// 只读聚合查询：不加 ORDER BY、不物化 BarRow，用来测数据湖扫描延迟。
[[nodiscard]] qft::core::Result<std::int64_t> count_bars(const CountBarsOptions& options);

struct RecentBarsOptions {
  std::filesystem::path data_root;
  std::string timeframe = "1m";
  std::string exchange;
  std::string symbol;
  std::size_t limit = 1000;     // 返回最近 N 根，按时间正序
  TimestampNs before_ns = 0;   // >0 时只取 ts < before_ns 的更早一根，用于向前翻页
};

// 图表首屏加载：只取最近 limit 根（ORDER BY ts DESC LIMIT n 后反转），
// 避免把整年 1m 数据一次性读进内存。before_ns 非空时取该时间点之前的
// 一页，图表拖到最左边界时用它继续加载更早的 K 线。
[[nodiscard]] qft::core::Result<std::vector<BarRow>> load_recent_bars(
    const RecentBarsOptions& options);

struct AggregatedBarsOptions {
  std::filesystem::path data_root;
  std::string exchange;
  std::string symbol;
  std::string source_timeframe = "1m";  // 目前从 1m 聚合
  std::string timeframe = "5m";         // 目标周期：5m / 15m / 1h 等
  std::size_t limit = 5000;
  TimestampNs before_ns = 0;
};

// 从 1m Parquet 用 DuckDB 聚合出更高周期：按 floor(ts / 周期) 分桶，
// open 取桶内最早、close 取桶内最新、high/low 取极值、volume/turnover 求和。
// 不需要单独导入 5m/15m/1h 数据；与 1m 同源，避免两套数据对不上。
[[nodiscard]] qft::core::Result<std::vector<BarRow>> load_aggregated_bars(
    const AggregatedBarsOptions& options);

// 返回数据湖中真正有 parquet 文件的周期（读 tf=* 目录），供 UI 周期下拉使用。
[[nodiscard]] std::vector<std::string> list_bar_timeframes(
    const std::filesystem::path& data_root, const std::string& exchange = {});

// 返回匹配的数据文件（按路径排序）。
[[nodiscard]] std::vector<std::filesystem::path> list_bar_files(
    const std::filesystem::path& data_root, const std::string& timeframe,
    const std::string& exchange);

}  // namespace qft::storage
