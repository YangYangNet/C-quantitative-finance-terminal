#include "qft/core/clock.hpp"

namespace qft::core {

VoidResult LogicClock::advance(Timestamp ts) noexcept {
  if (ts < now_) {
    return VoidResult::fail(
        make_error(Status::invalid_argument, "逻辑时钟不允许回退", __FILE__, __LINE__));
  }
  if (ts > now_) {
    now_ = ts;
  }
  ++sequence_;
  return make_void_ok();
}

}  // namespace qft::core
