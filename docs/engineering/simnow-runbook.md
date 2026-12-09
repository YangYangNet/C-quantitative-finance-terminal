# SimNow CTP 交易联调 Runbook

> 目标：换账号/换环境后 **10 分钟** 能复现一条从登录到四步验收的完整链路，
> 不再重复踩「前置地址过期 / 手机号当账号 / 未改密码 / 手填风控快照」这四个坑。
> 本文只记录实测过的口径；桩通过 ≠ SimNow 通过，四步全过前禁止合 main、打 tag。

## 1. 账号与凭据：两套，别混

| 用途 | 值 | 在哪看 |
|---|---|---|
| SimNow **网站**登录 | 注册手机号，例如 `198xxxx4362` | 注册时填的手机号 |
| CTP **交易 API** 登录（InvestorID） | **6 位纯数字**，例如 `283483` | 网站 → 个人中心 → 「投资者代码」；注册短信只给这个 |
| BrokerID | `9999` | 官网固定 |
| AppID / AuthCode | `simnow_client_test` / `0000000000000000`（16 个 0） | 官网固定 |
| 交易密码 | 网站「重置密码」后设置的那个 | 见 §3 |

**最常见的误判**：把注册手机号当 `--investor` 传给 API，柜台返回
`CTP:用户不活跃`。这时不是账号冻结、不是网络问题——只是账号标识错了。
换成 6 位 InvestorID 后，若密码不对会变成 `CTP:不合法的登录`。

| 柜台错误 | 含义 | 处理 |
|---|---|---|
| `CTP:用户不活跃` | InvestorID 不对/未激活 | 确认用的是 6 位投资者代码，不是手机号 |
| `CTP:不合法的登录` | CTP 密码不对，或账号状态/环境不匹配；SimNow 没有单独下发的隐藏「交易密码」 | 确认注册/重置后的密码与目标环境一致，必要时走 §3 重置；不要连续盲试 |
| `CTP:结算结果未确认` | 结算单未确认 | 确认 `ReqSettlementInfoConfirm` 已成功；会话状态应到 `Ready` |
| `ActionFlag 必须是删除('0')` | 撤单常量写反 | `'3'` 是改单；见 `ctp_fields.hpp::ctp_const` |

**锁定规则**：柜台提示「连续输错 10 次将被锁定，当前剩余 N 次」。
失败重试前先看剩余次数，**不要连续试密码**；剩余次数少时先找人确认密码。
网站「重置密码」不可用与这个计数无关，是网站自己的状态限制。

SDK 侧已把登录凭证错误（`不合法的登录`、`用户不活跃`）视为**永久失败**：
进程内不再自动重走认证链，一次 `qft-trade` 运行最多消耗 1 次机会，拿到
`Failed` 后必须换凭据重启进程。早期版本会自动重试，一次运行曾连试 5 次
（9→5），排查时别再把它当成"柜台自己重试"。网络/超时类失败仍按退避重连。

## 2. 前置地址：旧 IP 已停用

SimNow 2025-06-19 公告：`180.168.146.187` / `218.202.237.33` 系列全部停用。
现在本机实测可用的是 **7x24 环境**：

```
Trade Front: tcp://182.254.243.31:40001
Market Front: tcp://182.254.243.31:40011
BrokerID: 9999
```

7x24 服务时间：交易日 16:00～次日 09:00，非交易日 16:00～次日 12:00。
第一套 `182.254.243.31:30001/30002/30003` 本机实测不通；不要拿它们做连通性判定。
新注册账号需满第三个交易日才能用第二套/7x24 环境。

连通性自检（连不上先查这个，别怀疑代码）：

```powershell
$c = New-Object System.Net.Sockets.TcpClient
$iar = $c.BeginConnect('182.254.243.31', 40001, $null, $null)
$ok = $iar.AsyncWaitHandle.WaitOne(3000, $false)
"40001 $(if ($ok -and $c.Connected) {'OPEN'} else {'closed'})"
```

## 3. 首次使用必须改一次密码

SimNow 规定：注册后**必须在网站上修改一次密码**，账号才能用于 CTP API 登录。
没改过时，即使密码字符串和网站登录密码相同，API 也会报 `CTP:不合法的登录`。

重置入口**不在个人中心菜单里**（那里只有个人中心/入金/重置资金），而是独立页：

```
https://www.simnow.com.cn/static/resetPWDPage.action
```

手机号 + 短信验证码 → 设置新密码。若页面提示「系统当前状态不可以重置密码」，
这是网站侧状态限制，与 API 失败计数无关；等交易日时段再试，或用快期 V3
（`https://www.simnow.com.cn/download/KQ_V3_Option.zip`）登录后在客户端里改密。
快期热线 400-820-7951。

## 4. 构建：只编 Release，三个 preset

本项目**只编 Release**（ADR-035）：`/WX` 写在顶层 `add_compile_options`，与配置无关，
Release 同样对告警致命；仓库里没有运行期 `assert()`，Release 与 Debug 的行为差异只剩
优化器。Debug 相关预设已全部删除，不留作备用。

真实 SDK 放 `D:/Tools/ctp-sdk-6.7.11`：
`lib/thosttraderapi_se.lib`、`bin/thosttraderapi_se.dll`、`include/*.h`。
下载源 `http://www.openctp.cn/download/CTPAPI/CTP/ctp_6.7.11.zip`；
包内 `ThostFtdcUserApiDataType.h` 必须与本机金标 SHA-256 一致（6.7.11 官方头）。

| preset | SDK | 用途 | 本机实测（2026-12-09 Release） |
|---|---|---|---|
| `release` | OFF | 领域/存储/回测/桌面，交付验收 | 222 项 0 失败（1 项跳过） |
| `release-ctp` | 仓库内严格桩 | 交易线桩 + 官方头 golden 对拍 | 272 项 0 失败（1 项跳过，含 7 条 `CliProbe*` 用例） |
| `release-ctp-real` | 本机真 SDK | SimNow 联调；DLL 已 post-build 部署 | 222 项 0 失败（1 项跳过） |

CI 没有厂商头（`QFT_CTP_HEADER_DIR` 未设），因此 CI 的用例数比上表少一项——少的正是
厂商头 golden 对拍，属环境差异，不是门禁缺失。具体项数以当日 CI run 为准，不要拿
本地数字反推 CI。

脚本自动探测厂商头目录（`D:/Tools/ctp-sdk-6.7.11/include`）并通过 preset 传给
CMake，两条链的协议对拍口径因此一致；此前它只靠 CMakeCache 残留值生效，会出现
"某个构建目录少一项 golden"的口径漂移。

```powershell
& scripts/dev-build.ps1 -Preset release          # 主链
& scripts/dev-build.ps1 -Preset release-ctp      # 交易线桩
& scripts/dev-build.ps1 -Preset release-ctp-real # 真 SDK（需 QFT_CTP_SDK_ROOT）
```

真 SDK 构建不包含桩专用测试（`tests/test_trade_ctp_sdk.cpp` 只在 `QFT_CTP_SDK_STUB=ON` 时编译）。

## 5. 风控快照：不许手填

ctp 模式的 `equity / available / margin_used / positions` **一律来自柜台查询**
（`ReqQryTradingAccount` + `ReqQryInvestorPosition`），登录就绪后查一次，
`--account-refresh-ms` 可设周期刷新；任一查询失败或从未应答 → 拒单并落 `RejectEvent`。
`--equity/--available` 仅 sim 模式可用，ctp 模式传了直接退出码 2。

`--last-price` 仍需显式提供：CTP 交易 API 没有「最新价」回报字段（那是行情侧职责），
不提供则拒单，不用委托价冒充。`--price` 与 `--last-price` 都走 `Decimal::parse`
的 1e-8 定点解析，支持 `3100.5`；CLI 与领域层对同一字符串必须得到同一个 raw 值。

持仓映射：SDK 返回交易所合约代码，CLI 只把与 `--instrument` 相同的那个映射进内部
InstrumentId，避免把别的品种当成当前标的持仓。

`--exchange` 必填，不能默认 SHFE：rb 是 SHFE、i 是 DCE、IF 是 CFFEX，猜错会被柜台拒单。
SDK 在成交/部分成交/撤单完成/拒单终态事件上自行置账户刷新标志，CLI 的 OMS hook
是显式补充；工作线程 200ms 合并节流。刷新失败仍按"快照无效就拒单"处理，不回退到旧值。
`--cancel-timeout-ms` 默认 3000，撤单最多发 3 次（初次 + 2 次重试），仍未确认则在
退出摘要里记 `cancel_unconfirmed`。同一个撤销请求的 `OnRspOrderAction` 错误与
`OnErrRtnOrderAction` 只计一次 `cancel_rejects`，重试的新 request_id 才另计一次。

## 6. 结算对账与日报（收盘后 / 夜盘前）

```powershell
& build/release-ctp-real/apps/live/qft-trade.exe --feed ctp --reconcile `
    --db data/orders.db --flow data/ctp_flow `
    --front tcp://182.254.243.31:40001 --broker 9999 --investor 283483 `
    --password '<交易密码>' --app-id simnow_client_test --auth-code 0000000000000000 `
    --instrument rb2610 --exchange SHFE --price 3500 --qty 1 --multiplier 10 `
    --last-price 3500 --fee-rate 0.0005
```

这个模式**只查柜台、只比账，不下单**：

- 比对键是 **TradeID**（不是 OrderRef——OrderRef 只在进程内，重启后就没了，
  而结算对账恰恰跨重启）。本地从 SQLite 的事件里取 `FillEvent.broker_trade_id`，
  柜台从 `ReqQryTrade` 的回单里取 `TradeID`。
- 三类差异各有名字：柜台多一笔 → `recon-warn`；柜台少一笔 → `recon-missing-local`；
  数量不符 → `recon-qty-mismatch`。**有差异一律退出码 4**，明细追加落
  `logs/recon-YYYYMMDD.log`，这是有意的停摆，不要绕过。
- 日报落两处：SQLite 的 `daily_reports` 表（JSON 载荷，同一交易日覆盖写）与
  `logs/daily-YYYYMMDD.md`。字段与 M3 回测的 `metrics.json` 同构：
  `trade_count`（平仓笔数）、`turnover`、`fee_ratio`、`final_equity_raw` 同名同义，
  实盘另补 `fill_count`（成交笔数）、`total_fee_raw`、`realized_pnl_raw`、
  `available_raw`、`positions`、`unmatched_closing_qty`。
- `--fee-rate` 是单边费率（口径同引擎的 `fee_rate`），**必须填真实合约费率**，
  默认 0 意味着日报里的手续费是 0，不是"手续费为零"。
- 已实现盈亏按开平 FIFO 配对；配不上的平仓量记 `unmatched_closing_qty`，不猜盈亏。

## 7. 16:00 现场顺序：先探测，再四步

### 7.1 单次登录探测（先跑，最多消耗 1 次登录）

12/8 重置过密码，16:00 窗口一开先验证新密码是否生效。**不要一上来就跑四步**：
四步要登录 6 次，密码错了就是连烧 6 次机会。探测只走到会话 `Ready` 就退出，
不下单、不查单、不出日报，一次进程最多消耗 1 次登录，且脚本不会自动重试。

```powershell
# 推荐：密码写进一个仅当前用户可读的文件。命令不出现在脚本参数与 PowerShell
# 历史里；但密码仍会作为子进程 argv 短暂可见——Get-CimInstance Win32_Process
# 能查到 qft-trade 的 CommandLine。要彻底消除需 CLI 支持环境变量/stdin，
# 当前版本尚未实现，别把"用了 PasswordFile"说成"进程列表里看不到"。
# 文件只取第一行，去掉 BOM 与 CRLF；不要带引号，也不要留尾部空格之外的字符。
& scripts/simnow_probe.ps1 `
    -Exe build/release-ctp-real/apps/live/qft-trade.exe `
    -Investor 283483 -PasswordFile 'C:\secret\simnow.txt' `
    -Front tcp://182.254.243.31:40001

# 临时手输也可以：密码既进 PS 历史，也进子进程 argv：
#   -Password '<交易密码>'
```

`-Password` 与 `-PasswordFile` 二选一，同时给出脚本以退出码 15 拒绝，不静默偏向。
脚本先做 TCP 预检（不消耗登录），再校验 InvestorID 是 6 位数字（手机号是网站
登录名，不是 CTP 账号）。退出码带语义，现场直接看码不用猜：

`--probe` 在 CTP 入口里先于审计库打开就早退：探测只验凭据，即便 `--db` 指向真库、
里面有别的入口写的订单，也不会走账本恢复而误报"不认识的订单"。`--feed sim --probe`
会被显式拒绝（sim 没有 CTP 会话），避免把"跑完了"误当成"密码验过了"。
`--probe --equity 100` 这类 sim-only 的假账户参数也在早退之前被拒绝——探测不读
手工权益，否则等于用假值绕过风控还以为只做了登录检查。

| 码 | 含义 | 下一步 |
|---|---|---|
| 0 | 通过，`trading_day` 与结算确认都拿到 | 可以跑下面的四步 |
| 10 | 密码不合法 | 先看柜台剩余次数，别重试；必要时再重置 |
| 11 | 用户不活跃 | 换 6 位 InvestorID，不是手机号 |
| 12 | 结算结果未确认 | 查 `ReqSettlementInfoConfirm` |
| 13 | 前置不通/登录超时 | 查网络与服务窗口，与密码无关 |
| 14 | 运行期守卫降级 | 按 `[guard]` 现场定位，不许跳过 |
| 15 | 未识别 | 看 `logs/simnow-probe-YYYYMMDD.log` |

探测与四步的日志分开落盘，不要把 `simnow-probe-*.log` 当成四步已过的证据。

**注意**：16:00 前必须重建真 SDK 产物——12/8 20:06 的 `qft-trade.exe` 里没有
`f62ba5f` 的运行期守卫修复。构建命令见 §4，`--probe` 在 `--help` 里可查。

### 7.2 四步验收

探测通过后跑：

```powershell
& scripts/simnow_smoke.ps1 `
    -Exe build/release-ctp-real/apps/live/qft-trade.exe `
    -Investor 283483 -Password '<交易密码>' `
    -Exchange SHFE -Front tcp://182.254.243.31:40001
```

脚本步骤与判定：

1. **开仓落库**：限价单等到终态，SQLite 有事件；
2. **重启对账**：同 DB 再跑一次，`query_orders/query_trades` 零差异（覆盖 `priced_qty` 回放）；
3. **撤单**：`--cancel-after-ms`，柜台接受（`ActionFlag='0'`），不能出现「撤单被拒」；
4. **OrderRef 递增**：连续两次新 DB 开仓，第二次的 OrderRef 必须更大。

口径对应关系：第 1、3 步的 `审计落库 N 条事件` 就是 `OnRtnOrder`（受理/状态回显）与
`OnRtnTrade`（`FillEvent` 成交）进 OMS 的证据——不能只看"下单请求发出去"；第 2 步
在同一次重启里跑 `ReqQryOrder` + `ReqQryTrade`，用 `QueryEvent` 与本地终态逐单核对。
`OnRtnOrder` 的累计量只是回显，成交价只认 `OnRtnTrade`/`ReqQryTrade`。

任一步失败立刻停，打印柜台错误原文；日志 `logs/simnow-YYYYMMDD.log`。
先用桩验证脚本本身（不联网、不需账号）：

```powershell
& scripts/simnow_smoke.ps1 -Stub -Exe build/release-ctp/apps/live/qft-trade.exe
```

桩的 `MaxOrderRef` 固定，第 4 步递增断言在桩模式自动跳过——**这条只能由真实 SimNow 证明**。

## 8. 门禁

合并 main / 打 `v0.5-ctp` 与 `v0.5-trade` 两个 tag 的放行条件（三条全满足）：

1. CI 绿（含 `release-ctp` 桩步骤与官方头 golden 对拍）；
2. 四步联调全过；
3. 风控接真实账户快照（已实现并经桩验证）。

**当前状态（2026-12-09 盘点）**：第 1 条已满足（CI run #25/#26 在 Release 基线上
全绿，新增的 `Verify runtime invariants registry` 步骤另看后续 run）；第 3 条已实现
并经桩验证，但真实账户快照要到能登录柜台时才算真正验过。**第 2 条仍是唯一堵点**：
12/8 已重置密码，需在 12/9 16:00 窗口先跑 §7.1 的单次探测确认新密码生效，
再跑 §7.2 四步。探测未过之前不宣称 M5 完成、不打 tag、不进 M6。

三条之前，哪怕链路通了也只能叫「链路通了」，不能叫「可以交易」。
合并顺序：先 `feat/m5-ctp`，再 `feat/m5-trade`，两个 tag 分开打（回滚粒度不同）。
