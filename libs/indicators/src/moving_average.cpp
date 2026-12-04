#include <qft/indicators/moving_average.hpp>

#include <cmath>

namespace qft::indicators {
namespace {

std::vector<std::optional<double>> all_empty(std::size_t size) {
  return std::vector<std::optional<double>>(size);
}

}  // namespace

std::vector<std::optional<double>> sma(std::span<const std::int64_t> values,
                                       std::size_t period) {
  if (period == 0 || period > values.size()) return all_empty(values.size());
  std::vector<std::optional<double>> result(values.size());
  double sum = 0.0;
  for (std::size_t i = 0; i < values.size(); ++i) {
    sum += static_cast<double>(values[i]);
    if (i >= period) sum -= static_cast<double>(values[i - period]);
    if (i + 1 >= period) result[i] = sum / static_cast<double>(period);
  }
  return result;
}

std::vector<std::optional<double>> ema(std::span<const std::int64_t> values,
                                       std::size_t period) {
  if (period == 0 || period > values.size()) return all_empty(values.size());
  auto result = sma(values, period);
  const double alpha = 2.0 / (static_cast<double>(period) + 1.0);
  for (std::size_t i = period; i < values.size(); ++i) {
    result[i] = alpha * static_cast<double>(values[i]) +
                (1.0 - alpha) * (*result[i - 1]);
  }
  return result;
}

}  // namespace qft::indicators
