#include <qft/trade_ctp/order_binding.hpp>

#include <qft/core/decimal.hpp>

#include <algorithm>
#include <string>

namespace qft::trade_ctp {

bool OrderBinding::bind(const std::string& order_ref, qft::domain::OrderId local_id,
                        const qft::domain::ClientOrderId& client_id) {
  if (order_ref.empty() || local_id == qft::domain::kInvalidOrder) return false;
  std::lock_guard<std::mutex> lock(mu_);
  auto [it, inserted] = entries_.try_emplace(order_ref);
  if (!inserted) return false;  // 同一 OrderRef 不得覆盖已存在的绑定
  it->second.local_id = local_id;
  it->second.client_id = client_id;
  it->second.order_ref = order_ref;
  return true;
}

bool OrderBinding::rebind_from_report(const std::string& order_ref,
                                      std::string_view order_sys_id, std::int64_t front_id,
                                      std::int64_t session_id) {
  std::lock_guard<std::mutex> lock(mu_);
  auto it = entries_.find(order_ref);
  if (it == entries_.end()) return false;  // 未绑定：调用方需按 ClientOrderId 查回本地订单
  it->second.order_sys_id = std::string{order_sys_id};
  it->second.front_id = front_id;
  it->second.session_id = session_id;
  return true;
}

std::optional<BindingEntry> OrderBinding::find_by_ref(std::string_view order_ref) const {
  std::lock_guard<std::mutex> lock(mu_);
  auto it = entries_.find(std::string{order_ref});
  if (it == entries_.end()) return std::nullopt;
  return it->second;  // 快照副本：调用方不能拿着指针跨线程读
}

std::optional<BindingEntry> OrderBinding::find_by_local(qft::domain::OrderId local_id) const {
  std::lock_guard<std::mutex> lock(mu_);
  for (const auto& [ref, entry] : entries_) {
    (void)ref;
    if (entry.local_id == local_id) return entry;
  }
  return std::nullopt;
}

std::optional<BindingEntry> OrderBinding::find_by_sys_id(std::string_view order_sys_id) const {
  if (order_sys_id.empty()) return std::nullopt;
  std::lock_guard<std::mutex> lock(mu_);
  for (const auto& [ref, entry] : entries_) {
    (void)ref;
    if (entry.order_sys_id == order_sys_id) return entry;
  }
  return std::nullopt;
}

std::optional<qft::domain::Qty> OrderBinding::add_trade(const std::string& order_ref,
                                                        const std::string& trade_id,
                                                        qft::domain::Qty increment) {
  if (trade_id.empty() || increment.v <= 0) return std::nullopt;
  std::lock_guard<std::mutex> lock(mu_);
  auto it = entries_.find(order_ref);
  if (it == entries_.end()) return std::nullopt;
  BindingEntry& entry = it->second;
  if (!entry.seen_trade_ids.insert(trade_id).second) return std::nullopt;  // 重复成交
  entry.cumulative_filled =
      qft::domain::Qty{qft::core::saturated_add(entry.cumulative_filled.v, increment.v)};
  return entry.cumulative_filled;
}

std::string OrderRefAllocator::next() {
  ++last_ref_;
  return std::to_string(last_ref_);
}

}  // namespace qft::trade_ctp
