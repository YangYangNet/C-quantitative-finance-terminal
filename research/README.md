# 离线研究层

> 决策见 [ADR-039](../docs/参考/架构决策记录.md#adr-039三层选型复核与-python-离线研究层)、[ADR-040](../docs/参考/架构决策记录.md#adr-040产品主线重定义为虚拟资金决策模型验证闭环) 与 [决策闭环](../docs/架构/决策闭环.md)。

Python 只做**离线**因子挖掘、参数搜索与统计建模；执行决策模型仍是纯 C++，在回测与虚拟资金决策闭环中运行同一份代码。两者之间的唯一交接面是 Parquet 数据湖：研究层只读数据湖，产出参数、规则或 ONNX 模型，不回写数据湖、不进安装包。

## 边界

| 允许 | 禁止 |
|---|---|
| 只读枚举 / 查询数据湖 Parquet | 写数据湖、改 staging、改虚拟账本 |
| 用 Python 生态做因子与参数研究 | 在 `qfterm` 进程内嵌 Python |
| 导出参数 / 规则 / ONNX 给 C++ 决策模型 | 把 Python 脚本当成在线决策路径 |

## 目录

- `qft_research/lake.py`：`ReadOnlyLake`，只读枚举与目录指纹（无写 API）。
- `qft_research/lake_duckdb.py`：可选 DuckDB 只读查询；未安装依赖时显式报错，不静默降级。
- `qft_research/backtest.py`：与 C++ `MaCrossStrategy` + `run_backtest` 同口径的纯标准库参考实现。
- `qft_research/golden.py`：与 `qft-cli backtest` 逐字段对拍的黄金用例。
- `requirements.in` / `requirements.lock`：研究栈依赖意图与精确版本锁定。

## 运行黄金对拍（零第三方依赖）

```bash
PYTHONPATH=research python -m qft_research.golden \
    --cli build/release/apps/cli/qft-cli.exe \
    --work build/research-golden
```

该命令会：生成确定性 bar CSV → 用 `qft-cli import csv` 建湖 → 记录湖目录指纹 → 分别跑 Python 参考回测与 `qft-cli backtest` → 逐字段对拍 `trades.csv` 与 `metrics.json` → 再次比对指纹证明研究层只读。CI / ctest 中以 `Research.GoldenMatchesCppBacktest` 注册。

## 依赖锁定

`requirements.lock` 固定 Python 3.12 研究栈的精确版本。黄金对拍链路刻意只用标准库，保证离线环境与 CI 都能跑；需要真实 Parquet 内容查询时安装锁定依赖并调用 `lake_duckdb.py`。

注意：本机 PyPI 不可达，该锁文件的版本号为离线基线，**尚未执行过 `pip install` 联网解析验证**；不要把它当作已实测可安装的环境。
