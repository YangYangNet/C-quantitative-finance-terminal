#include "qft/core/money.hpp"

namespace qft::core {

std::string to_string(Price p, int decimals) { return p.v.to_string(decimals); }
std::string to_string(Money m, int decimals) { return m.v.to_string(decimals); }
std::string to_string(Qty q) { return std::to_string(q.v); }

}  // namespace qft::core
