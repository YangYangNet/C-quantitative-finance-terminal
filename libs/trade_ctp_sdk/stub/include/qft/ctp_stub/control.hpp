#pragma once

// 测试替身的行为开关（只在 QFT_CTP_SDK_STUB=ON 时存在）。
namespace qft::ctp_stub {

// 报单注入场景：正常 / 柜台拒单 / 部分成交后补齐。
// 桩按官方 6.7.11 语义驱动回调，用于验证翻译层不会把 OrderSubmitStatus
// 或累计成交量认错；它不是实盘模拟。
enum class InsertScenario : int { Normal = 0, Reject = 1, PartialFill = 2 };

void set_auto_fill(bool enabled) noexcept;
void set_disconnect_after_ready_ms(int delay_ms) noexcept;
void set_insert_scenario(InsertScenario scenario) noexcept;
// 注入柜台拒绝登录（模拟密码错/账号不活跃）。用于验证 SDK 不会自动重试，
// 否则一次运行会耗光柜台的"连续输错 N 次锁定"余额。
void set_login_fail(bool fail) noexcept;
void reset() noexcept;

}  // namespace qft::ctp_stub
