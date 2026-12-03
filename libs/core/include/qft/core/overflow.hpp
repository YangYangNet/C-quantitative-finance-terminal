#pragma once

namespace qft::core {

namespace detail {
// 线程局部：每个工作线程独立，避免多线程回测互相污染。
inline thread_local bool arithmetic_overflow_flag = false;
}  // namespace detail

// 算术溢出粘性标志：饱和运算后可用它判断"结果被裁剪过"。
// 需要严格语义的调用方应直接用 Result 返回版本，而不是检查这个标志。
[[nodiscard]] inline bool arithmetic_overflow() noexcept {
  return detail::arithmetic_overflow_flag;
}
inline void clear_arithmetic_overflow() noexcept { detail::arithmetic_overflow_flag = false; }
inline void set_arithmetic_overflow() noexcept { detail::arithmetic_overflow_flag = true; }

}  // namespace qft::core
