#pragma once

// 测试替身的行为开关（只在 QFT_CTP_SDK_STUB=ON 时存在）。
namespace qft::ctp_stub {

void set_auto_fill(bool enabled) noexcept;
void set_disconnect_after_ready_ms(int delay_ms) noexcept;
void reset() noexcept;

}  // namespace qft::ctp_stub
