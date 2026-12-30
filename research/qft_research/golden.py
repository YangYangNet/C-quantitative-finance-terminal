"""Python ↔ C++ 回测黄金对拍（ADR-039，ctest: Research.GoldenMatchesCppBacktest）。

只用 Python 标准库 + qft-cli：
1. 生成确定性 bar CSV，用 qft-cli 导入数据湖；
2. 记录数据湖目录指纹（只读证明基线）；
3. Python 参考回测与 qft-cli backtest 分别产出 trades.csv / metrics.json；
4. 逐行逐字段精确对拍，并断言数据湖指纹未变。
"""

from __future__ import annotations

import argparse
import hashlib
import json
import math
import random
import shutil
import subprocess
import sys
from pathlib import Path

from .backtest import Config, run_reference_backtest
from .lake import ReadOnlyLake

SYMBOL = "GOLDEN"
FAST = 3
SLOW = 8
CASH_YUAN = 1_000_000
FEE_RATE = 0.0005
SLIPPAGE_BPS = 2
BARS = 240
START_NS = 1735689600 * 1_000_000_000  # 2025-01-01T00:00:00Z


def make_bars(count: int = BARS) -> list[dict[str, int]]:
    """确定性价格序列：趋势 + 周期波动 + 固定种子噪声，确保快慢均线多次交叉。"""
    rng = random.Random(20261230)
    bars: list[dict[str, int]] = []
    price = 3500.0
    for i in range(count):
        open_price = price
        drift = 0.35 * math.sin(i / 6.0) + 0.22 * math.cos(i / 17.0)
        noise = rng.uniform(-1.2, 1.2)
        price = max(100.0, open_price + drift + noise)
        high = max(open_price, price) + rng.uniform(0.1, 0.8)
        low = min(open_price, price) - rng.uniform(0.1, 0.8)
        to_raw = lambda v: int(round(v * 100_000_000))  # noqa: E731
        bars.append(
            {
                "ts": START_NS + i * 60 * 1_000_000_000,
                "symbol": SYMBOL,
                "open": to_raw(open_price),
                "high": to_raw(high),
                "low": to_raw(low),
                "close": to_raw(price),
                "volume": 1,
            }
        )
    return bars


def write_source_csv(path: Path, bars: list[dict[str, int]]) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    lines = ["ts,symbol,open,high,low,close,volume"]
    for bar in bars:
        lines.append(
            f"{bar['ts']},{bar['symbol']},{bar['open']},{bar['high']},"
            f"{bar['low']},{bar['close']},{bar['volume']}"
        )
    path.write_text("\n".join(lines) + "\n", encoding="ascii", newline="\n")


def run_cli(cli: Path, args: list[str]) -> str:
    result = subprocess.run(
        [str(cli), *args],
        capture_output=True,
        text=True,
        encoding="utf-8",
        errors="replace",
        timeout=120,
    )
    if result.returncode != 0:
        raise RuntimeError(
            f"qft-cli 失败 code={result.returncode} args={args}\n"
            f"stdout={result.stdout}\nstderr={result.stderr}"
        )
    return result.stdout


def first_diff(a: str, b: str) -> str:
    al, bl = a.splitlines(), b.splitlines()
    for index in range(max(len(al), len(bl))):
        left = al[index] if index < len(al) else "<EOF>"
        right = bl[index] if index < len(bl) else "<EOF>"
        if left != right:
            return f"line {index + 1}\n  python: {left}\n  cpp   : {right}"
    return "unknown"


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description="Python ↔ C++ 回测黄金对拍")
    parser.add_argument("--cli", required=True, type=Path, help="qft-cli 可执行文件路径")
    parser.add_argument("--work", required=True, type=Path, help="隔离工作目录")
    args = parser.parse_args(argv)

    cli: Path = args.cli.resolve()
    work: Path = args.work.resolve()
    if not cli.is_file():
        raise SystemExit(f"找不到 qft-cli：{cli}")

    source = work / "source" / "bars.csv"
    lake_root = work / "lake"
    out_dir = work / "out"
    if lake_root.exists():
        shutil.rmtree(lake_root)
    out_dir.mkdir(parents=True, exist_ok=True)
    bars = make_bars()
    write_source_csv(source, bars)

    run_cli(
        cli,
        [
            "import", "csv",
            "--file", str(source),
            "--tf", "1m",
            "--exchange", "SHFE",
            "--data-dir", str(lake_root),
        ],
    )
    lake = ReadOnlyLake(lake_root)
    files = lake.parquet_files()
    if not files:
        raise RuntimeError("qft-cli 导入后数据湖没有 Parquet 文件")
    before = lake.fingerprint()

    config = Config(
        fast=FAST,
        slow=SLOW,
        cash_yuan=CASH_YUAN,
        fee_rate=FEE_RATE,
        slippage_bps=SLIPPAGE_BPS,
    )
    py_trades, py_metrics = run_reference_backtest(bars, config)

    cpp_trades_path = out_dir / "cpp_trades.csv"
    cpp_metrics_path = out_dir / "cpp_metrics.json"
    stdout = run_cli(
        cli,
        [
            "backtest",
            "--tf", "1m",
            "--exchange", "SHFE",
            "--symbol", SYMBOL,
            "--data-dir", str(lake_root),
            "--fast", str(FAST),
            "--slow", str(SLOW),
            "--cash", str(CASH_YUAN),
            "--fee", str(FEE_RATE),
            "--slippage", str(SLIPPAGE_BPS),
            "--trades", str(cpp_trades_path),
            "--report", str(cpp_metrics_path),
        ],
    )
    if "lookahead_violations=0" not in stdout:
        raise RuntimeError(f"C++ 回测出现未来函数违规：{stdout.strip()}")

    cpp_trades = cpp_trades_path.read_text(encoding="utf-8")
    cpp_metrics = cpp_metrics_path.read_text(encoding="utf-8")
    if py_trades != cpp_trades:
        raise RuntimeError("trades.csv 与 C++ 不一致：" + first_diff(py_trades, cpp_trades))
    if py_metrics != cpp_metrics:
        raise RuntimeError("metrics.json 与 C++ 不一致：" + first_diff(py_metrics, cpp_metrics))

    cpp_obj = json.loads(cpp_metrics)
    # 空集对拍没有判据力度：必须产生真实成交。
    if int(cpp_obj["trade_count"]) < 4:
        raise RuntimeError(f"黄金数据集成交太少，对拍没有牙：trade_count={cpp_obj['trade_count']}")

    lake.assert_unchanged(before)
    digest = hashlib.sha256(cpp_trades.encode("utf-8")).hexdigest()[:16]
    print(
        f"RESEARCH-GOLDEN trades={cpp_obj['trade_count']} "
        f"metrics_keys={len(cpp_obj)} lake_files={len(files)} "
        f"read_only=ok trades_sha256={digest}"
    )
    return 0


if __name__ == "__main__":
    sys.exit(main())
