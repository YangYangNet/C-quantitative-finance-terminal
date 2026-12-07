# 文档索引

设计文档按**职责**分目录：一个目录只回答一类问题，实现细节集中在 `subsystems/`。

| 目录 | 回答什么问题 | 文档 |
|---|---|---|
| [overview/](overview/) | 为什么做、做什么、什么时候做 | [愿景](overview/vision.md) · [需求规格](overview/requirements.md) · [路线图](overview/roadmap.md) |
| [architecture/](architecture/) | 系统怎么分层、领域对象长什么样 | [总体架构](architecture/architecture.md) · [领域模型](architecture/domain-model.md) |
| [subsystems/](subsystems/) | 每个子系统具体怎么实现 | [行情数据](subsystems/market-data.md) · [存储与数据湖](subsystems/storage.md) · [回测引擎](subsystems/backtest.md) · [模拟柜台与审计恢复](subsystems/simtrade.md) · [交易执行与风控](subsystems/execution-risk.md) · [用户界面](subsystems/ui.md) · [策略 SDK](subsystems/strategy-sdk.md) |
| [engineering/](engineering/) | 用什么工具、按什么规矩写 | [技术栈与选型](engineering/tech-stack.md) · [工程实践](engineering/engineering.md) |
| [reference/](reference/) | 决策记录与速查 | [架构决策记录](reference/adr.md) · [附录](reference/appendix.md) |
| [notes/](notes/README.md) | 踩过的坑、验证过的命令、外部接口的变化 | [踩坑与关键信息](notes/README.md) |

## 按目的选读

**30 分钟了解全貌**：[愿景](overview/vision.md) → [总体架构](architecture/architecture.md)（§1–§5）→ [路线图](overview/roadmap.md)

**准备写第一行代码**：[总体架构](architecture/architecture.md) → [领域模型](architecture/domain-model.md) → [工程实践](engineering/engineering.md) → [技术栈](engineering/tech-stack.md) → [路线图](overview/roadmap.md) 的 M0

**准备接实盘**：[交易执行与风控](subsystems/execution-risk.md) → [行情数据](subsystems/market-data.md) → [领域模型](architecture/domain-model.md) 的订单状态机 → [存储](subsystems/storage.md) 的审计与快照

**想确认某个技术取舍**：[架构决策记录](reference/adr.md)（14 条），每条含背景、替代方案与代价

**查配置、CLI、错误码、术语**：[附录](reference/appendix.md)

## 约定

- 引用同一文档的章节写 `§n`，例如"架构 §9"；引用别的文档写链接 + 章节，例如"[领域模型](architecture/domain-model.md) §6"。
- 跨文档链接一律相对路径。`python scripts/check_docs_links.py` 会校验文件与 `#锚点` 是否都存在，CI 会跑。
- 文档即契约：实现与文档冲突时**先改文档再改代码**；重大取舍补一条 ADR，不删除旧 ADR。
- 新文档放进既有目录；确实不属于任何一类时，先讨论再新建目录，不要平铺在 `docs/` 根下。
- 环境事故、第三方库与接口的坑、验证过的命令，记到 `notes/`，一条一事；影响架构的结论再写进设计文档并补 ADR。

> 返回 [项目 README](../README.md)
