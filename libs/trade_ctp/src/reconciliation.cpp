#include <qft/trade_ctp/reconciliation.hpp>

#include <algorithm>
#include <map>
#include <string>
#include <utility>

namespace qft::trade_ctp {
namespace {

// 按比对键建索引；同一个键只保留最后一次出现（重复回报不应放大数量）。
std::map<std::string, ReconEntry> index_by_key(const std::vector<ReconEntry>& entries) {
  std::map<std::string, ReconEntry> index;
  for (const ReconEntry& entry : entries) {
    if (entry.key.empty()) continue;
    index[entry.key] = entry;
  }
  return index;
}

}  // namespace

std::string_view recon_kind_name(ReconKind kind) noexcept {
  switch (kind) {
    case ReconKind::Warn:
      return "recon-warn";
    case ReconKind::MissingLocal:
      return "recon-missing-local";
    case ReconKind::QtyMismatch:
      return "recon-qty-mismatch";
  }
  return "recon-unknown";
}

std::vector<ReconDiff> reconcile_orders(const std::vector<ReconEntry>& local,
                                        const std::vector<ReconEntry>& counter) {
  const auto local_index = index_by_key(local);
  const auto counter_index = index_by_key(counter);
  std::vector<ReconDiff> diffs;

  for (const auto& [key, entry] : counter_index) {
    const auto it = local_index.find(key);
    if (it == local_index.end()) {
      // 柜台有、本地没有：柜台多出一笔本地不认的成交。
      diffs.push_back(ReconDiff{ReconKind::Warn, key, entry.label, 0, entry.qty,
                                "柜台有此记录，本地没有对应记录"});
      continue;
    }
    if (it->second.qty != entry.qty) {
      diffs.push_back(ReconDiff{ReconKind::QtyMismatch, key, entry.label, it->second.qty,
                                entry.qty, "数量与柜台不一致"});
    }
  }

  for (const auto& [key, entry] : local_index) {
    if (counter_index.find(key) == counter_index.end()) {
      // 本地有、柜台没有：本地记了一笔柜台不认的成交。
      diffs.push_back(ReconDiff{ReconKind::MissingLocal, key, entry.label, entry.qty, 0,
                                "本地有此记录，柜台查无此单"});
    }
  }

  // 稳定排序：先按类型名，再按比对键，日志与日报的顺序可复现。
  std::sort(diffs.begin(), diffs.end(), [](const ReconDiff& a, const ReconDiff& b) {
    const std::string_view ka = recon_kind_name(a.kind);
    const std::string_view kb = recon_kind_name(b.kind);
    if (ka != kb) return ka < kb;
    return a.key < b.key;
  });
  return diffs;
}

std::string format_recon_diff(const ReconDiff& diff) {
  std::string text = "[";
  text += recon_kind_name(diff.kind);
  text += "] key=";
  text += diff.key;
  if (!diff.label.empty()) {
    text += " label=";
    text += diff.label;
  }
  text += " local=";
  text += std::to_string(diff.local_qty);
  text += " counter=";
  text += std::to_string(diff.counter_qty);
  if (!diff.detail.empty()) {
    text += " ";
    text += diff.detail;
  }
  return text;
}

}  // namespace qft::trade_ctp
