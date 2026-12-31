#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "qft/core/types.hpp"
#include "qft/engine/types.hpp"
#include "qft/market/types.hpp"
#include "qft/strategy/params.hpp"

namespace qft::strategy {

// 决策模型与外界交互的唯一通道：拿不到系统时钟、文件、网络或其他层对象。
struct StrategyContext {
  std::function<core::Timestamp()> now;
  std::function<std::int64_t(const std::string&)> position_qty;
  std::function<core::Money()> cash;
  std::function<core::Money()> equity;
  // 最近 n 根已封口 bar（含当前刚封口那根），绝不泄露未来。
  std::function<std::vector<market::Bar>(const std::string&, std::size_t)> history;
  std::function<void(engine::DecisionAction, const std::string&, std::int64_t, std::string)> publish;
  std::function<void(const std::string&, std::int64_t, std::string)> target_position_publish;
  std::function<std::int64_t(const std::string&)> param_int;
  std::function<core::Decimal(const std::string&)> param_decimal;
  std::function<bool(const std::string&)> param_bool;
  std::function<void(std::string_view)> log;

  [[nodiscard]] core::Timestamp current_ts() const { return now ? now() : 0; }
  void decide(engine::DecisionAction action, const std::string& symbol, std::int64_t qty,
              std::string reason) const {
    if (publish) publish(action, symbol, qty, std::move(reason));
  }
  // 目标仓位语法糖：按目标持股数自动换算为买入/卖出/清仓增量。
  void target_position(const std::string& symbol, std::int64_t target, std::string reason) const {
    if (target_position_publish) {
      target_position_publish(symbol, target, std::move(reason));
    }
  }
};

// 决策模型基类：只产出决策意图，不直接改账本、不自行成交。
class Strategy {
 public:
  virtual ~Strategy() = default;

  [[nodiscard]] virtual std::string_view name() const noexcept = 0;
  [[nodiscard]] virtual std::string_view version() const noexcept = 0;
  [[nodiscard]] virtual ParamSchema schema() const = 0;

  virtual void on_start(StrategyContext& ctx) { (void)ctx; }
  virtual void on_bar(StrategyContext& ctx, const market::Bar& bar) {
    (void)ctx;
    (void)bar;
  }
  // 虚拟成交回执回调（仅决策运行期间产生）。
  virtual void on_fill(StrategyContext& ctx, const engine::VirtualFill& fill) {
    (void)ctx;
    (void)fill;
  }
  // 定时回调：按逻辑时间对齐间隔触发，不读系统时钟。
  virtual void on_timer(StrategyContext& ctx) { (void)ctx; }
  virtual void on_stop(StrategyContext& ctx) { (void)ctx; }

  // 沙盒重启时可保存/恢复模型内部状态（由实现自行序列化为字符串）。
  [[nodiscard]] virtual std::string save_state() const { return {}; }
  virtual void load_state(std::string_view state) { (void)state; }
};

// 模型注册表：按名字创建模型实例，供沙盒/回测/CLI 共用。
class StrategyRegistry {
 public:
  using Factory = std::function<std::unique_ptr<Strategy>()>;

  static StrategyRegistry& instance();

  void register_factory(const std::string& name, Factory factory);
  [[nodiscard]] std::unique_ptr<Strategy> create(const std::string& name) const;
  [[nodiscard]] std::vector<std::string> names() const;
  [[nodiscard]] bool contains(const std::string& name) const;

 private:
  std::map<std::string, Factory> factories_;
};

// 幂等注册内置模型；可重复调用。
void register_builtin_strategies();

}  // namespace qft::strategy
