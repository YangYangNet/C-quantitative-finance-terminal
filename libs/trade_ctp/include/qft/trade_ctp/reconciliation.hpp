#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace qft::trade_ctp {

// 结算对账的三类差异。名字会出现在 logs/recon-YYYYMMDD.log 与日报里，
// 属于对外契约，不要随意改写。
enum class ReconKind {
  Warn,          // 柜台有、本地没有：柜台多出一笔本地不认的成交
  MissingLocal,  // 本地有、柜台没有：本地记了一笔柜台不认的成交
  QtyMismatch,   // 两侧都有，但累计成交量对不上
};

[[nodiscard]] std::string_view recon_kind_name(ReconKind kind) noexcept;

// 一笔记录在两侧的对照。key 是比对键：
// 成交级用 CTP TradeID（它既在柜台查成交里、也在本地事件的 broker_trade_id 里
// 持久化，跨重启仍然对得上）；订单级用 OrderRef。
struct ReconEntry {
  std::string key;
  std::string label;    // 辅助标识：合约代码等
  std::int64_t qty{0};  // 成交量（手）
};

struct ReconDiff {
  ReconKind kind{ReconKind::Warn};
  std::string key;
  std::string label;
  std::int64_t local_qty{0};
  std::int64_t counter_qty{0};
  std::string detail;
};

// 本地（order_events 投影）与柜台（查成交/查单）逐笔比对。
// 只比两侧都能对上的键；单边出现的各自成一条差异。
[[nodiscard]] std::vector<ReconDiff> reconcile_orders(const std::vector<ReconEntry>& local,
                                                       const std::vector<ReconEntry>& counter);

// 单条差异的可读文本："[recon-qty-mismatch] key=... local=2 counter=3 ..."。
[[nodiscard]] std::string format_recon_diff(const ReconDiff& diff);

}  // namespace qft::trade_ctp
