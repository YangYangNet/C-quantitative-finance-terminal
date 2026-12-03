#!/usr/bin/env python3
"""生成用于 M1 验收的 1m K 线 CSV（默认 30 天，UTC）。

用法：
    python scripts/gen_sample_bars.py --out D:/tmp/rb2601-1m.csv --days 30
"""
from __future__ import annotations

import argparse
from datetime import datetime, timedelta, timezone
from pathlib import Path


def main() -> int:
    parser = argparse.ArgumentParser(description="生成 1m K 线 CSV")
    parser.add_argument("--out", required=True, help="输出 CSV 路径")
    parser.add_argument("--symbol", default="rb2601")
    parser.add_argument("--days", type=int, default=30)
    parser.add_argument(
        "--start", default="2026-01-01T00:00:00Z", help="起始时间（UTC ISO8601）"
    )
    args = parser.parse_args()

    if args.days <= 0:
        parser.error("--days 必须为正数")

    start = datetime.fromisoformat(args.start.replace("Z", "+00:00"))
    if start.tzinfo is None:
        start = start.replace(tzinfo=timezone.utc)
    start = start.astimezone(timezone.utc)

    out = Path(args.out)
    out.parent.mkdir(parents=True, exist_ok=True)
    ns_per_minute = 60_000_000_000
    with out.open("w", encoding="utf-8", newline="\n") as stream:
        stream.write("ts,close_ts,symbol,open,high,low,close,volume\n")
        for minute in range(args.days * 1440):
            moment = start + timedelta(minutes=minute)
            ts = int(moment.timestamp() * 1_000_000_000)
            price = 350_000_000_000 + (minute % 240) * 100_000
            stream.write(
                f"{ts},{ts + ns_per_minute},{args.symbol},"
                f"{price},{price + 50_000_000},{price - 50_000_000},"
                f"{price + 20_000_000},100\n"
            )
    print(f"已生成 {args.days * 1440} 行：{out}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
