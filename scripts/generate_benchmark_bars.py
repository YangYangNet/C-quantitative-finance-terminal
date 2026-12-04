"""生成可复现的大体量 1m K 线 CSV，用于 M2 百万根图表验收。

价格列按项目契约写成 1e-8 定点整数；时间戳为 UTC epoch 毫秒。
默认生成一个合约 1,000,000 根连续 1m Bar（约 694 天）。
"""
from __future__ import annotations

import argparse
import datetime as dt
import pathlib

SCALE = 100_000_000
MINUTE_NS = 60_000_000_000
MINUTE_MS = 60_000


def main() -> None:
    parser = argparse.ArgumentParser()
    parser.add_argument("--out", required=True, help="输出 CSV 路径")
    parser.add_argument("--symbol", default="BENCH1M")
    parser.add_argument("--rows", type=int, default=1_000_000)
    parser.add_argument("--start", default="2021-01-01T00:00:00Z")
    args = parser.parse_args()

    start_ms = int(dt.datetime.fromisoformat(args.start.replace("Z", "+00:00")).timestamp() * 1000)
    out = pathlib.Path(args.out)
    out.parent.mkdir(parents=True, exist_ok=True)

    base = 35_000 * SCALE
    with out.open("w", encoding="utf-8", newline="") as stream:
        stream.write("ts,close_ts,symbol,open,high,low,close,volume\n")
        for i in range(args.rows):
            ts = start_ms + i * MINUTE_MS
            wave = int(2_000 * SCALE * __import__("math").sin(i / 720.0))
            drift = (i % 97) - 48
            open_price = base + wave + drift * 1_000_000
            close_price = open_price + ((i * 37) % 21 - 10) * 100_000
            high = max(open_price, close_price) + 1_500_000
            low = min(open_price, close_price) - 1_500_000
            volume = 100 + (i * 13) % 900
            stream.write(
                f"{ts},{ts + MINUTE_MS},{args.symbol},"
                f"{open_price},{high},{low},{close_price},{volume}\n"
            )
    print(f"wrote {args.rows} rows -> {out} ({out.stat().st_size / 1e6:.1f} MB)")


if __name__ == "__main__":
    main()
