# 行情与交易接口的坑

## 2026-12-03 CTP 版本：6.7.x，接口按版本文档对齐

- **现象**：CTP 前后台必须版本匹配，不同期货公司给的 `ThostFtdcTraderApi.h` 字段会差一两个。
- **原因**：上期技术按版本发布 API，生产环境版本由期货公司决定，不以最新为准。
- **对策**：以目标期货公司提供的 API 包为准；用 openctp 的版本对照表核对接口 XML（`https://github.com/openctp/openctp`，各版本目录下 `*.xml`），把版本号写进 `third_party/ctp/VERSION` 与运行日志。
- **范围**：CTP 6.7.x。

## 2026-12-03 CTP 的 `OrderRef` 必须从 `MaxOrderRef` 之后继续

- **现象**：自己从 1 开始编号，当天第二次启动时报"报单引用重复"。
- **原因**：`OrderRef` 在 FrontID + SessionID + OrderRef 三元组内唯一，登录后柜台会返回当天已用的 `MaxOrderRef`。
- **对策**：`ReqUserLogin` 成功后读 `MaxOrderRef`，本地序号从 `MaxOrderRef + 1` 起；断线重连后重新读取，不能沿用内存里的计数。
- **范围**：CTP Trader API。

## 2026-12-03 CTP 字符串是 GBK，直接塞进 `std::string` 会出乱码

- **现象**：合约名、错误信息在 Qt 界面上显示为乱码。
- **原因**：CTP 结构体里的 `char[]` 字段是 GBK 编码，Windows 中文环境默认代码页也是 936，但 Qt 内部按 UTF-8 处理。
- **对策**：适配器边界统一转 UTF-8（`MultiByteToWideChar(936)` 再转 UTF-8），领域层只认 UTF-8；把转换封装在一个函数里，禁止零散调用。
- **范围**：Windows + CTP。

## 2026-12-03 上期所区分平今/平昨，其他交易所不区分

- **现象**：平仓报单被拒，提示"平仓标志错误"。
- **原因**：上期所（SHFE/INE）用 `THOST_FTDC_OF_CloseToday` / `THOST_FTDC_OF_CloseYesterday`；其他交易所用 `THOST_FTDC_OF_Close` 即可。
- **对策**：适配器根据交易所与持仓自动选择，策略层只表达"平仓"，不感知交易所差异。
- **范围**：CTP，中国期货。

## 2026-12-03 Binance 在 2026-03 拆分了 WebSocket 域名

- **现象**：旧文档里的 `wss://fstream.binance.com/ws/...` 仍可用，但公共行情流迁到了 `/public/ws/...`。
- **原因**：Binance 把公共行情与用户数据流拆到不同路径，便于独立限流。
- **对策**：base URL 做成配置项，不硬编码；公共行情用 `wss://fstream.binance.com/public/ws/<stream>`，用户数据流用 listenKey 建连；testnet 单独一套域名。
- **范围**：Binance USDⓈ-M Futures，2026 年起。

## 2026-12-03 Binance 限频是"权重"不是"次数"

- **现象**：批量下单时先收到 429，继续发就被 418 封 IP。
- **原因**：REST 按 endpoint 权重累计（每分钟上限），WebSocket 连接数也有上限；418 是封禁，不是普通限流。
- **对策**：本地令牌桶按权重预扣，收到 429 指数退避并暂停该 endpoint；收到 418 立即停止全部请求并告警。
- **范围**：Binance REST API。

## 2026-12-03 郑商所合约代码是三位年月

- **现象**：按四位年月拼 `MA2605` 查不到合约，实际是 `MA605`。
- **原因**：CZCE 用三位年月（年份末位 + 两位月份），大商所/上期所/中金所用四位。
- **对策**：`InstrumentId` 解析时按交易所规则处理，不要假设统一四位；回放与录制里保留原始代码字符串。
- **范围**：中国期货，CZCE。

## 2026-12-03 夜盘属于下一个交易日

- **现象**：周五夜盘（21:00–02:30）的成交被记到周五，导致日盈亏错位。
- **原因**：交易所按交易日结算，夜盘计入下一交易日（周五夜盘属于下周一）。
- **对策**：`TradingDay` 由交易日历计算，不取自然日；行情入库时同时存 `ts` 与 `trading_day`。
- **范围**：中国期货。

> 返回 [踩坑与关键信息](README.md)
