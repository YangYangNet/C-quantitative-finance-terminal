#!/usr/bin/env python3
"""Download real Binance spot klines and convert them to qft-cli CSV format.

The repository does not ship market data. This script is used by the M1 benchmark:

    python scripts/fetch_benchmark_data.py --out-dir D:/qft-bench-data

It writes:
    <out-dir>/BTCUSDT-1d-5y.csv   5 years of daily bars
    <out-dir>/BTCUSDT-1m-1y.csv   1 year of 1-minute bars

Prices are converted to the 1e-8 fixed-point integers expected by the importer,
so 3500.5 becomes 350050000000.
"""

from __future__ import annotations

import argparse
import csv
import datetime as dt
import io
import json
import pathlib
import subprocess
import urllib.request
import zipfile

SCALE = 100_000_000
API = "https://api.binance.com/api/v3/klines"
MONTHLY = (
    "https://data.binance.vision/data/spot/monthly/klines/{symbol}/{tf}/"
    "{symbol}-{tf}-{month}.zip"
)


def fetch_bytes(url: str) -> bytes:
    """The sandbox proxy occasionally returns 502; retry, then fall back to curl."""
    for _ in range(3):
        try:
            with urllib.request.urlopen(url, timeout=180) as response:
                return response.read()
        except OSError:
            pass
    return subprocess.check_output(
        ["curl", "-L", "--max-time", "180", "--proxy", "http://127.0.0.1:7897", "-sS", url]
    )


def fixed(text: str) -> str:
    return str(int(round(float(text) * SCALE)))


def row_from_klines(k: list, symbol: str) -> list[str]:
    # open_time, open, high, low, close, volume, close_time, quote_volume, ...
    return [
        str(int(k[0])),
        str(int(k[6])),
        symbol,
        fixed(k[1]),
        fixed(k[2]),
        fixed(k[3]),
        fixed(k[4]),
        "0",
        fixed(k[5]),
        fixed(k[7]),
        "0",
        "0",
    ]


def write_csv(path: pathlib.Path, rows: list[list[str]]) -> None:
    with path.open("w", encoding="utf-8", newline="") as out:
        writer = csv.writer(out, lineterminator="\n")
        writer.writerow(
            [
                "ts",
                "close_ts",
                "symbol",
                "open",
                "high",
                "low",
                "close",
                "settlement",
                "volume",
                "turnover",
                "open_interest",
                "bar_index",
            ]
        )
        writer.writerows(rows)
    print(f"wrote {path} ({len(rows)} rows)")


def fetch_daily(symbol: str, years: int, end: dt.date) -> list[list[str]]:
    end_ms = int(
        dt.datetime(end.year, end.month, end.day, tzinfo=dt.timezone.utc).timestamp() * 1000
    )
    start = end - dt.timedelta(days=365 * years)
    start_ms = int(
        dt.datetime(start.year, start.month, start.day, tzinfo=dt.timezone.utc).timestamp() * 1000
    )
    rows: list[list[str]] = []
    cursor = start_ms
    while cursor < end_ms:
        url = f"{API}?symbol={symbol}&interval=1d&limit=1000&startTime={cursor}&endTime={end_ms}"
        batch = json.loads(fetch_bytes(url))
        if not batch:
            break
        rows.extend(row_from_klines(k, symbol) for k in batch)
        cursor = int(batch[-1][0]) + 1
    return rows


def fetch_monthly_1m(symbol: str, months: list[str]) -> list[list[str]]:
    rows: list[list[str]] = []
    for month in months:
        url = MONTHLY.format(symbol=symbol, tf="1m", month=month)
        print(f"downloading {url}")
        archive = fetch_bytes(url)
        with zipfile.ZipFile(io.BytesIO(archive)) as zipped:
            name = next(n for n in zipped.namelist() if n.endswith(".csv"))
            with zipped.open(name) as source:
                text = io.TextIOWrapper(source, encoding="utf-8")
                reader = csv.reader(text)
                rows.extend(row_from_klines(k, symbol) for k in reader)
        print(f"  cumulative rows: {len(rows)}")
    return rows


def main() -> None:
    parser = argparse.ArgumentParser()
    parser.add_argument("--out-dir", default="D:/qft-bench-data")
    parser.add_argument("--symbol", default="BTCUSDT")
    parser.add_argument("--end-date", default="2025-12-31")
    parser.add_argument("--month-start", default="2025-01")
    parser.add_argument("--month-end", default="2025-12")
    args = parser.parse_args()

    out_dir = pathlib.Path(args.out_dir)
    out_dir.mkdir(parents=True, exist_ok=True)
    end = dt.date.fromisoformat(args.end_date)

    daily = fetch_daily(args.symbol, 5, end)
    write_csv(out_dir / f"{args.symbol}-1d-5y.csv", daily)

    year, month = map(int, args.month_start.split("-"))
    end_year, end_month = map(int, args.month_end.split("-"))
    months: list[str] = []
    while (year, month) <= (end_year, end_month):
        months.append(f"{year:04d}-{month:02d}")
        month += 1
        if month == 13:
            year, month = year + 1, 1
    minutes = fetch_monthly_1m(args.symbol, months)
    write_csv(out_dir / f"{args.symbol}-1m-1y.csv", minutes)


if __name__ == "__main__":
    main()
