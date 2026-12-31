#include "qft/strategy/params.hpp"

#include <cmath>
#include <set>
#include <utility>

namespace qft::strategy {

namespace {

core::Error invalid(std::string msg) {
  return core::make_error(core::Status::invalid_argument, std::move(msg), __FILE__, __LINE__);
}

}  // namespace

bool ParamSet::contains(const std::string& name) const {
  return values_.find(name) != values_.end();
}

std::int64_t ParamSet::integer(const std::string& name) const {
  const auto it = values_.find(name);
  if (it == values_.end() || it->second.type != ParamType::integer) return 0;
  return it->second.integer;
}

core::Decimal ParamSet::decimal(const std::string& name) const {
  const auto it = values_.find(name);
  if (it == values_.end() || it->second.type != ParamType::decimal) return core::Decimal{};
  const auto parsed = core::Decimal::parse(it->second.text);
  return parsed.has_value() ? *parsed : core::Decimal{};
}

bool ParamSet::boolean(const std::string& name) const {
  const auto it = values_.find(name);
  if (it == values_.end() || it->second.type != ParamType::boolean) return false;
  return it->second.boolean;
}

const std::string& ParamSet::text(const std::string& name) const {
  static const std::string empty;
  const auto it = values_.find(name);
  if (it == values_.end() || it->second.type != ParamType::text) return empty;
  return it->second.text;
}

ParamSchema& ParamSchema::add(ParamSpec spec) {
  specs_.push_back(std::move(spec));
  return *this;
}

core::Result<ParamSet> ParamSchema::validate(
    const std::map<std::string, std::string>& values) const {
  std::set<std::string> known;
  ParamSet out;

  for (const auto& spec : specs_) {
    known.insert(spec.name);
    const auto it = values.find(spec.name);
    const std::string raw = it == values.end() ? spec.default_value : it->second;

    ParamValue value;
    value.type = spec.type;

    switch (spec.type) {
      case ParamType::integer: {
        try {
          std::size_t consumed = 0;
          const long long parsed = std::stoll(raw, &consumed);
          if (consumed != raw.size()) {
            return core::Result<ParamSet>::fail(
                invalid("参数 " + spec.name + " 不是合法整数: " + raw));
          }
          value.integer = static_cast<std::int64_t>(parsed);
        } catch (const std::exception&) {
          return core::Result<ParamSet>::fail(
              invalid("参数 " + spec.name + " 不是合法整数: " + raw));
        }
        if (spec.has_range) {
          const double d = static_cast<double>(value.integer);
          if (std::isnan(d) || d < spec.min_value || d > spec.max_value) {
            return core::Result<ParamSet>::fail(invalid("参数 " + spec.name +
                                                        " 超出范围 [" +
                                                        std::to_string(static_cast<long long>(
                                                            spec.min_value)) +
                                                        ", " +
                                                        std::to_string(static_cast<long long>(
                                                            spec.max_value)) +
                                                        "]"));
          }
        }
        break;
      }
      case ParamType::decimal: {
        const auto parsed = core::Decimal::parse(raw);
        if (!parsed.has_value()) {
          return core::Result<ParamSet>::fail(
              invalid("参数 " + spec.name + " 不是合法定点数: " + raw));
        }
        value.text = raw;
        if (spec.has_range) {
          const double d = static_cast<double>(parsed->raw()) / 1e8;
          if (d < spec.min_value || d > spec.max_value) {
            return core::Result<ParamSet>::fail(
                invalid("参数 " + spec.name + " 超出范围: " + raw));
          }
        }
        break;
      }
      case ParamType::boolean: {
        if (raw == "true" || raw == "1") {
          value.boolean = true;
        } else if (raw == "false" || raw == "0") {
          value.boolean = false;
        } else {
          return core::Result<ParamSet>::fail(
              invalid("参数 " + spec.name + " 不是合法布尔值: " + raw));
        }
        break;
      }
      case ParamType::text:
        value.text = raw;
        break;
    }
    out.values_.emplace(spec.name, std::move(value));
  }

  for (const auto& [key, unused] : values) {
    (void)unused;
    if (known.find(key) == known.end()) {
      return core::Result<ParamSet>::fail(invalid("未知参数: " + key));
    }
  }
  return core::Result<ParamSet>::ok(std::move(out));
}

}  // namespace qft::strategy
