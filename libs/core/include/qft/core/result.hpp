#pragma once

#include <memory>
#include <string>
#include <utility>
#include <variant>

namespace qft::core {

enum class Status {
  ok,
  invalid_argument,
  numeric_parse_error,
  arithmetic_overflow,
  io_error,
  config_error,
  market_data_error,
  engine_error
};

struct Error {
  Status code{Status::invalid_argument};
  std::string message;
  std::string file;
  int line{0};
};

[[nodiscard]] inline Error make_error(Status code, std::string message,
                                      std::string file = {}, int line = 0) {
  return Error{code, std::move(message), std::move(file), line};
}

template <class T>
class Result {
 public:
  Result() : value_(T{}) {}
  static Result ok(T value) {
    Result r;
    r.value_ = std::move(value);
    return r;
  }
  static Result fail(Error error) {
    Result r;
    r.value_ = std::move(error);
    return r;
  }

  [[nodiscard]] bool has_value() const noexcept {
    return std::holds_alternative<T>(value_);
  }
  [[nodiscard]] explicit operator bool() const noexcept { return has_value(); }
  [[nodiscard]] const T& value() const { return std::get<T>(value_); }
  [[nodiscard]] T& value() { return std::get<T>(value_); }
  [[nodiscard]] const T* operator->() const { return std::addressof(value()); }
  [[nodiscard]] T* operator->() { return std::addressof(value()); }
  [[nodiscard]] const T& operator*() const { return value(); }
  [[nodiscard]] T& operator*() { return value(); }
  [[nodiscard]] const Error& error() const { return std::get<Error>(value_); }

 private:
  std::variant<T, Error> value_;
};

using VoidResult = Result<std::monostate>;

[[nodiscard]] inline VoidResult make_void_ok() {
  return VoidResult::ok(std::monostate{});
}

}  // namespace qft::core
