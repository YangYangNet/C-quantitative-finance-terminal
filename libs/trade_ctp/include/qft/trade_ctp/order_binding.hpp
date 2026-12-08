#pragma once

#include <qft/domain/order.hpp>

#include <cstdint>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <string_view>

// 订单重绑定：CTP 用 OrderRef(数字串) + FrontID + SessionID 标识一笔报单，
// 本地用 OrderId/ClientOrderId。启动时从 OnRtnOrder 回放可重建映射；
// 断线重连后 FrontID/SessionID 变化，OrderRef 仍是稳定主键（同交易日）。
//
// 本类只维护映射与"已见成交"，不驱动状态机、不写 IO。
// 线程模型：SDK 回调线程写 rebind/add_trade，主线程查 find_*。所有操作都在
// 内部加锁，查询返回快照副本而不是内部指针，避免跨线程悬挂/数据竞争。
namespace qft::trade_ctp {

struct BindingEntry {
  qft::domain::OrderId local_id{qft::domain::kInvalidOrder};
  qft::domain::ClientOrderId client_id{};
  std::string order_ref;
  std::string order_sys_id;
  std::int64_t front_id{0};
  std::int64_t session_id{0};

  // CTP OnRtnTrade 给的是本次增量，domain FillEvent 要累计量。
  // 这里维护已累计成交量与已见成交编号，保证重复回报不重复累计。
  qft::domain::Qty cumulative_filled{0};
  std::set<std::string> seen_trade_ids{};
};

class OrderBinding {
 public:
  // 本地下单时建立：OrderRef -> 本地 OrderId/ClientOrderId。
  [[nodiscard]] bool bind(const std::string& order_ref, qft::domain::OrderId local_id,
                          const qft::domain::ClientOrderId& client_id);

  // 柜台回报重绑定（重启/在途订单）：从 OnRtnOrder 的 OrderRef 找回本地订单。
  // 返回是否已登记；front/session/sys_id 更新到已有条目。
  [[nodiscard]] bool rebind_from_report(const std::string& order_ref, std::string_view order_sys_id,
                                        std::int64_t front_id, std::int64_t session_id);

  [[nodiscard]] std::optional<BindingEntry> find_by_ref(std::string_view order_ref) const;
  [[nodiscard]] std::optional<BindingEntry> find_by_local(qft::domain::OrderId local_id) const;
  [[nodiscard]] std::optional<BindingEntry> find_by_sys_id(std::string_view order_sys_id) const;

  // 记录一笔增量成交；返回累计成交量。重复 trade_id 返回 nullopt（不改累计）。
  [[nodiscard]] std::optional<qft::domain::Qty> add_trade(const std::string& order_ref,
                                                          const std::string& trade_id,
                                                          qft::domain::Qty increment);

  [[nodiscard]] std::size_t size() const noexcept { return entries_.size(); }

 private:
  mutable std::mutex mu_;
  std::map<std::string, BindingEntry> entries_;
};

// OrderRef 分配器：从登录回报的 MaxOrderRef 之后开始，严格递增。
// 不读时钟、不产生随机，重启时由调用方传入上次最大值恢复。
class OrderRefAllocator {
 public:
  explicit OrderRefAllocator(std::uint64_t last_ref = 0) noexcept : last_ref_(last_ref) {}

  // 返回下一位 OrderRef 的字符串形式（CTP 报单引用是数字串）。
  [[nodiscard]] std::string next();
  [[nodiscard]] std::uint64_t last_ref() const noexcept { return last_ref_; }

 private:
  std::uint64_t last_ref_{0};
};

}  // namespace qft::trade_ctp
