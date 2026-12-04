#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace qft::indicators {

// 指标通用约定：输出与输入等长，下标一一对应（方便直接叠加在 K 线同一根上）。
// 前 period-1 个是预热期，值为 nullopt；第 period-1 个开始有值。
// period == 0 或 period > 输入长度时全部为 nullopt，不抛异常、不截断序列。

// 简单移动平均：窗口内算术平均。用滚动和，O(n)。
[[nodiscard]] std::vector<std::optional<double>> sma(std::span<const std::int64_t> values,
                                                      std::size_t period);

// 指数移动平均：首值用前 period 根的 SMA 播种（i == period-1），
// 之后 ema[i] = alpha * values[i] + (1-alpha) * ema[i-1]，alpha = 2/(period+1)。
[[nodiscard]] std::vector<std::optional<double>> ema(std::span<const std::int64_t> values,
                                                      std::size_t period);

}  // namespace qft::indicators
