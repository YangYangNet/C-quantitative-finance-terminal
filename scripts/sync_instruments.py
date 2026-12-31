#!/usr/bin/env python
# -*- coding: utf-8 -*-
"""同步 A 股全市场合约元数据到 config/instruments.csv。

数据源（公开行情页，无需密钥）：
- 全量 A 股列表 / 总市值：新浪 Market_Center.getHQNodeData（node=hs_a）
- 行业分类：新浪行情节点树中的「申万一级」行业（31 个）成分股

用法：
  python scripts/sync_instruments.py [--out config/instruments.csv]

说明：
- 市值取行情接口返回的总市值（原始单位万元 → 亿元，四舍五入），是同步时点快照；
  指数沿用原 CSV 中的指数行，不在此脚本覆盖范围内。
- 每手股数：科创板（sh688）200，其余 100；最小变动价位 0.01。
- 重复运行会重新生成整份股票清单，保留原有指数行；需要指数清单时请先运行一次保留模板。
"""
from __future__ import annotations

import argparse
import io
import json
import os
import subprocess
import sys
import time
import urllib.parse

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.dirname(HERE)
SINA_QUOTES = "https://vip.stock.finance.sina.com.cn/quotes_service/api/json_v2.php/Market_Center.getHQNodeData"
SINA_HQ_NODES = "https://vip.stock.finance.sina.com.cn/quotes_service/api/json_v2.php/Market_Center.getHQNodes"
PAGE_SIZE = 100
UA = "Mozilla/5.0 (Windows NT 10.0; Win64; x64) QFT-Instrument-Sync/1.0"

INDEX_ROWS_FALLBACK = [
    ("sh000001", "SH", "上证指数"),
    ("sz399001", "SZ", "深证成指"),
    ("sh000016", "SH", "上证50"),
    ("sh000300", "SH", "沪深300"),
    ("sh000688", "SH", "科创50"),
    ("sh000852", "SH", "中证1000"),
    ("sh000905", "SH", "中证500"),
    ("sz399006", "SZ", "创业板指"),
]


def fetch(url: str, encoding: str = "utf-8") -> str:
    """优先用 curl（Windows schannel/代理兼容性更好），失败回退 urllib。"""
    last_err = ""
    for attempt in range(4):
        try:
            proc = subprocess.run(
                ["curl", "-sS", "--max-time", "30", "-H", "User-Agent: " + UA,
                 "-H", "Referer: https://finance.sina.com.cn/", url],
                capture_output=True, timeout=40)
            if proc.returncode == 0 and proc.stdout:
                return proc.stdout.decode(encoding, "replace")
            last_err = proc.stderr.decode("utf-8", "replace")[:120]
        except Exception as exc:  # noqa: BLE001
            last_err = repr(exc)
        time.sleep(0.4 * (attempt + 1))
    raise RuntimeError(f"拉取失败: {url} ({last_err})")


def load_json_page(url: str):
    text = fetch(url)
    try:
        return json.loads(text)
    except json.JSONDecodeError as exc:
        raise RuntimeError(f"响应不是合法 JSON: {text[:120]}") from exc


def fetch_universe():
    rows = []
    page = 1
    while True:
        qs = urllib.parse.urlencode({
            "page": page, "num": PAGE_SIZE, "sort": "symbol", "asc": 1,
            "node": "hs_a", "symbol": "", "_s_r_a": "page",
        })
        data = load_json_page(SINA_QUOTES + "?" + qs)
        if not data:
            break
        rows.extend(data)
        if len(rows) % 1000 < PAGE_SIZE:
            print(f"  A 股列表第 {page} 页，累计 {len(rows)} 只", flush=True)
        if len(data) < PAGE_SIZE:
            break
        page += 1
    return rows


def _find_node(node, name):
    if isinstance(node, list):
        if len(node) > 1 and isinstance(node[1], list):
            if node[0] == name:
                return node
            for child in node[1]:
                found = _find_node(child, name)
                if found is not None:
                    return found
        else:
            for item in node:
                found = _find_node(item, name)
                if found is not None:
                    return found
    return None


def fetch_industries():
    """返回 {申万一级行业名: [symbol, ...]}。"""
    tree = json.loads(fetch(SINA_HQ_NODES))
    node = _find_node(tree, "申万一级")
    if node is None:
        raise RuntimeError("新浪节点树中未找到「申万一级」行业")
    result: dict[str, list[str]] = {}
    entries = [c for c in node[1] if isinstance(c, list) and len(c) >= 3]
    total_nodes = len(entries)
    for idx, entry in enumerate(entries, 1):
        name = str(entry[0])
        code = str(entry[2])
        symbols: list[str] = []
        page = 1
        while True:
            qs = urllib.parse.urlencode({
                "page": page, "num": PAGE_SIZE, "sort": "symbol", "asc": 1,
                "node": code, "symbol": "", "_s_r_a": "page",
            })
            data = load_json_page(SINA_QUOTES + "?" + qs) or []
            for item in data:
                sym = str(item.get("symbol", ""))
                if sym:
                    symbols.append(sym)
            if len(data) < PAGE_SIZE or page >= 30:
                break
            page += 1
        result[name] = symbols
        print(f"  申万一级 {idx}/{total_nodes}（{name}: {len(symbols)} 只）", flush=True)
    return result


def normalize(symbol: str) -> str:
    s = symbol.strip().lower()
    if s.startswith(("sh", "sz", "bj")):
        return s
    if len(s) == 6 and s.isdigit():
        if s.startswith(("60", "68", "90", "50")):
            return "sh" + s
        if s.startswith(("00", "30", "20")):
            return "sz" + s
        if s.startswith(("43", "83", "87", "88", "92")):
            return "bj" + s
    return ""


def read_existing_indices(path: str):
    if not os.path.exists(path):
        return INDEX_ROWS_FALLBACK
    rows = []
    with io.open(path, "r", encoding="utf-8-sig") as f:
        lines = f.read().splitlines()
    if not lines:
        return INDEX_ROWS_FALLBACK
    header = lines[0].split(",")
    try:
        i_code = header.index("code")
        i_exch = header.index("exchange")
        i_name = header.index("name")
        i_prod = header.index("product")
    except ValueError:
        return INDEX_ROWS_FALLBACK
    for line in lines[1:]:
        if not line.strip() or line.startswith("#"):
            continue
        cols = line.split(",")
        if len(cols) <= i_prod:
            continue
        if cols[i_prod] == "index":
            rows.append((cols[i_code], cols[i_exch], cols[i_name]))
    return rows or INDEX_ROWS_FALLBACK


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--out", default=os.path.join(REPO, "config", "instruments.csv"))
    args = ap.parse_args()
    out_path = args.out

    print("1/3 拉取全部 A 股行情列表（含总市值）…", flush=True)
    universe = fetch_universe()
    print(f"  共 {len(universe)} 条", flush=True)

    print("2/3 拉取申万一级行业分类成分…", flush=True)
    industries = fetch_industries()
    symbol_industry: dict[str, str] = {}
    conflicts = 0
    for raw, symbols in industries.items():
        for sym in symbols:
            key = normalize(sym)
            if not key:
                continue
            if key in symbol_industry and symbol_industry[key] != raw:
                conflicts += 1
                continue
            symbol_industry[key] = raw

    print("3/3 写出 CSV…", flush=True)
    stocks: dict[str, tuple] = {}
    skipped_code = 0
    missing_industry = 0
    for item in universe:
        sym = normalize(str(item.get("symbol", "")))
        # 仅保留 A 股：沪市 60/68、深市 00/30、北交所 4/8/92。
        if not sym or not (sym.startswith(("sh60", "sh68", "sz00", "sz30")) or
                           sym.startswith(("bj4", "bj8", "bj92"))):
            skipped_code += 1
            continue
        name = str(item.get("name", "")).strip().replace(" ", "")
        if not name:
            continue
        ind = symbol_industry.get(sym, "")
        if not ind:
            ind = "综合"
            missing_industry += 1
        try:
            mktcap_wan = float(item.get("mktcap") or 0)
        except (TypeError, ValueError):
            mktcap_wan = 0.0
        cap_yi = int(round(mktcap_wan / 10000.0)) if mktcap_wan > 0 else 0
        exchange = "SH" if sym.startswith("sh") else ("SZ" if sym.startswith("sz") else "BJ")
        lot = 200 if sym.startswith("sh688") else 100
        stocks[sym] = (sym, exchange, name, "stock", ind, str(cap_yi) if cap_yi > 0 else "",
                       1, "0.01", lot)

    if not stocks:
        print("未获取到任何股票，终止。", file=sys.stderr)
        return 1

    indices = read_existing_indices(out_path)
    lines = ["code,exchange,name,product,industry,market_cap,multiplier,tick_size,lot_size,"
             "list_date,delist_date,sessions\n"]
    lines.append(f"# 股票清单由 scripts/sync_instruments.py 从新浪公开行情同步；"
                 f"共 {len(stocks)} 只；市值为同步时点（亿元）\n")
    for code, exch, name in indices:
        lines.append(f"{code},{exch},{name},index,,,1,0.01,1,,0,09:30-11:30;13:00-15:00\n")
    # 排序：沪市（主板→科创板）→ 深市（主板→创业板）→ 北交所，各自按代码。
    def sort_key(code: str):
        rank = 0 if code.startswith("sh") else (1 if code.startswith("sz") else 2)
        return (rank, code)

    for sym in sorted(stocks, key=sort_key):
        _, exch, name, prod, ind, cap, mult, tick, lot = stocks[sym]
        lines.append(f"{sym},{exch},{name},{prod},{ind},{cap},{mult},{tick},{lot},,0,"
                     "09:30-11:30;13:00-15:00\n")

    os.makedirs(os.path.dirname(out_path) or ".", exist_ok=True)
    with io.open(out_path, "w", encoding="utf-8-sig", newline="\n") as f:
        f.write("".join(lines))

    from collections import Counter
    ind_counts = Counter(v[4] for v in stocks.values())
    print(f"已写出 {out_path}")
    print(f"  股票 {len(stocks)} 只，指数 {len(indices)} 个；跳过非 A 股 {skipped_code} 条；"
          f"无行业归入综合 {missing_industry} 只；行业冲突 {conflicts} 条")
    print("  行业分布：" + "，".join(f"{k} {v}" for k, v in ind_counts.most_common()))
    return 0


if __name__ == "__main__":
    sys.exit(main())
