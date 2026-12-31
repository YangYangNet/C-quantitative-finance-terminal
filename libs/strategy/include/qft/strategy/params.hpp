#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

#include "qft/core/decimal.hpp"
#include "qft/core/result.hpp"

namespace qft::strategy {

enum class ParamType { integer, decimal, boolean, text };

struct ParamSpec {
  std::string name;
  ParamType type{ParamType::integer};
  std::string default_value;
  bool has_range{false};
  double min_value{0.0};
  double max_value{0.0};
  std::string description;
};

// 参数值：整数、1e-8 定点（以字符串保存解析结果）、布尔、文本。
struct ParamValue {
  ParamType type{ParamType::text};
  std::int64_t integer{0};
  std::string text;  // decimal 存原始字符串，避免二次解析丢失精度
  bool boolean{false};
};

class ParamSet {
 public:
  [[nodiscard]] bool contains(const std::string& name) const;
  [[nodiscard]] std::int64_t integer(const std::string& name) const;
  [[nodiscard]] core::Decimal decimal(const std::string& name) const;
  [[nodiscard]] bool boolean(const std::string& name) const;
  [[nodiscard]] const std::string& text(const std::string& name) const;
  [[nodiscard]] const std::map<std::string, ParamValue>& values() const noexcept {
    return values_;
  }

 private:
  friend class ParamSchema;
  std::map<std::string, ParamValue> values_;
};

// 参数即契约：模型在代码里声明 schema，UI/CLI/实验共用同一套校验。
class ParamSchema {
 public:
  ParamSchema& add(ParamSpec spec);

  [[nodiscard]] const std::vector<ParamSpec>& specs() const noexcept { return specs_; }

  // 未提供的参数取默认值；未知参数、类型不符、越界一律报错，不静默忽略。
  [[nodiscard]] core::Result<ParamSet> validate(
      const std::map<std::string, std::string>& values) const;

 private:
  std::vector<ParamSpec> specs_;
};

}  // namespace qft::strategy
