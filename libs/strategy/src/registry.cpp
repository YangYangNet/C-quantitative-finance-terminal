#include "qft/strategy/strategy.hpp"

#include <utility>

#include "qft/strategy/ma_cross.hpp"

namespace qft::strategy {

StrategyRegistry& StrategyRegistry::instance() {
  static StrategyRegistry registry;
  return registry;
}

void StrategyRegistry::register_factory(const std::string& name, Factory factory) {
  factories_[name] = std::move(factory);
}

std::unique_ptr<Strategy> StrategyRegistry::create(const std::string& name) const {
  const auto it = factories_.find(name);
  if (it == factories_.end()) return nullptr;
  return it->second();
}

bool StrategyRegistry::contains(const std::string& name) const {
  return factories_.find(name) != factories_.end();
}

std::vector<std::string> StrategyRegistry::names() const {
  std::vector<std::string> out;
  out.reserve(factories_.size());
  for (const auto& [name, unused] : factories_) {
    (void)unused;
    out.push_back(name);
  }
  return out;
}

void register_builtin_strategies() {
  auto& registry = StrategyRegistry::instance();
  registry.register_factory("ma_cross", [] { return std::make_unique<MaCrossStrategy>(); });
}

}  // namespace qft::strategy
