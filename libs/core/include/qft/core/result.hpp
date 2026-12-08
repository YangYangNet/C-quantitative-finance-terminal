#pragma once

#include <optional>
#include <string>
#include <utility>

namespace qft::core {

// 错误码与设计文档一致（docs/reference/appendix.md §E）。
enum class Status : int {
  ok = 0,
  config_parse_error = 1001,
  data_dir_not_writable = 1002,
  instrument_not_found = 2001,
  // 新增错误码（文档约定只增不改）：数值格式与算术溢出和"配置解析"分开，
  // 调用方据此区分"配置写错"和"数据内容非法"。
  numeric_parse_error = 1005,
  arithmetic_overflow = 1006,
  invalid_transition = 5003,  // 订单状态机非法迁移（docs/reference/appendix.md §E）
  internal_error = 9001,
};

struct Error {
  Status code{Status::internal_error};
  std::string message;
};

inline Error make_error(Status code, std::string message) {
  return Error{code, std::move(message)};
}

// 业务错误走 Result，不用异常；T 不需要默认构造。
template <class T>
class Result {
 public:
  Result(T value) : value_(std::move(value)) {}
  Result(Error error) : error_(std::move(error)) {}

  static Result ok(T value) { return Result(std::move(value)); }
  static Result fail(Error error) { return Result(std::move(error)); }

  [[nodiscard]] bool has_value() const noexcept { return value_.has_value(); }
  [[nodiscard]] explicit operator bool() const noexcept { return has_value(); }

  [[nodiscard]] T& value() & { return *value_; }
  [[nodiscard]] const T& value() const& { return *value_; }
  [[nodiscard]] T&& value() && { return std::move(*value_); }

  [[nodiscard]] const Error& error() const& { return *error_; }

  [[nodiscard]] T& operator*() & { return *value_; }
  [[nodiscard]] const T& operator*() const& { return *value_; }
  [[nodiscard]] T* operator->() & { return &*value_; }
  [[nodiscard]] const T* operator->() const& { return &*value_; }

 private:
  std::optional<T> value_;
  std::optional<Error> error_;
};

template <>
class Result<void> {
 public:
  Result() = default;
  Result(Error error) : error_(std::move(error)) {}

  static Result ok() { return Result(); }
  static Result fail(Error error) { return Result(std::move(error)); }

  [[nodiscard]] bool has_value() const noexcept { return !error_.has_value(); }
  [[nodiscard]] explicit operator bool() const noexcept { return has_value(); }
  [[nodiscard]] const Error& error() const { return *error_; }

 private:
  std::optional<Error> error_;
};

}  // namespace qft::core
