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
// 撤单行为注入：延迟终态/成功应答，或直接回指定 ErrorID 拒绝。
void set_cancel_delay_ms(int delay_ms) noexcept;
void set_cancel_reject(int error_id) noexcept;
[[nodiscard]] int cancel_attempt_count() noexcept;
// 账户/持仓查询失败注入：验证刷新失败必须让快照 invalid，风控拒单。
void set_account_query_fail(bool fail) noexcept;
void set_position_query_fail(bool fail) noexcept;
// 资金查询应答延迟：用来验证"查询在途时不并发发下一次"。
// 同时暴露资金查询次数，验证合并窗口真的把事件风暴压成一次查询。
void set_account_query_delay_ms(int delay_ms) noexcept;
[[nodiscard]] int account_query_count() noexcept;
// 成交延迟：报单后 N 毫秒才推成交回报。用来构造"撤单时单还活着"这种时序。
void set_fill_delay_ms(int delay_ms) noexcept;
// 对账差异注入：1=柜台多一笔 2=柜台少一笔 3=数量不符（0=不注入）。
void set_recon_diff_mode(int mode) noexcept;
// 查单时故意不回某笔单：验证"本地在途但柜台查无此单"的反向告警。
void set_query_order_omit(bool omit) noexcept;
void reset() noexcept;

}  // namespace qft::ctp_stub
