"""纯标准库 Python 参考实现：与 C++ 执行链逐字段一致的双均线基线沙盒。

口径来源：qft::core::Decimal（1e-8 定点、half away from zero）、qft::market::QualityGate /
BarAggregator、qft::engine::PaperBroker / VirtualLedger、qft::strategy::MaCrossStrategy /
SandboxRunner。用于 MD-11 黄金对拍与研究层回测。
"""

from __future__ import annotations

import hashlib
import math
from typing import Any, Iterable

SCALE = 100_000_000
MINUTE_NS = 60_000_000_000
CST_OFFSET_NS = 8 * 3600 * 1_000_000_000
TIMEFRAME_NS = {
    "m1": 60_000_000_000,
    "m5": 300_000_000_000,
    "m15": 900_000_000_000,
    "h1": 3_600_000_000_000,
    "d1": 86_400_000_000_000,
}

# QualityFlag 位值
FLAG_DUPLICATE = 1 << 0
FLAG_OUT_OF_ORDER = 1 << 1
FLAG_STALE = 1 << 2
FLAG_GAP = 1 << 3
FLAG_ANOMALOUS_JUMP = 1 << 4
FLAG_ZERO_VOLUME = 1 << 5
FLAG_TURNOVER_SATURATED = 1 << 6
BLOCKING_FLAGS = (
    FLAG_DUPLICATE
    | FLAG_OUT_OF_ORDER
    | FLAG_STALE
    | FLAG_GAP
    | FLAG_ANOMALOUS_JUMP
    | FLAG_ZERO_VOLUME
)


def parse_fixed(text: str) -> int:
    """解析 8 位以内小数字符串为 1e-8 定点整数。"""
    text = text.strip()
    if not text:
        raise ValueError("空的价格字符串")
    sign = 1
    if text[0] in "+-":
        sign = -1 if text[0] == "-" else 1
        text = text[1:]
    if "." in text:
        whole, frac = text.split(".", 1)
    else:
        whole, frac = text, ""
    if not whole.isdigit():
        raise ValueError(f"非法定点数: {text!r}")
    if len(frac) > 8:
        raise ValueError(f"小数位超过 8 位: {text!r}")
    raw = int(whole) * SCALE + int((frac + "0" * 8)[:8] or "0")
    return sign * raw


def fmt_fixed(raw: int, decimals: int = 8) -> str:
    """按 C++ Decimal::to_string 口径格式化（half away from zero）。"""
    decimals = max(0, min(8, decimals))
    factor = 10 ** (8 - decimals)
    magnitude = abs(raw)
    quotient, remainder = divmod(magnitude, factor)
    if remainder * 2 >= factor:
        quotient += 1
    if quotient == 0:
        negative = False
    else:
        negative = raw < 0
    if decimals == 0:
        return ("-" if negative else "") + str(quotient)
    base = 10**decimals
    whole, frac = divmod(quotient, base)
    return ("-" if negative else "") + f"{whole}.{frac:0{decimals}d}"


def div_round_half_away(numerator: int, denominator: int) -> int:
    """round(numerator / denominator)，half away from zero；denominator > 0。"""
    if denominator <= 0:
        raise ValueError("denominator must be positive")
    if numerator == 0:
        return 0
    negative = numerator < 0
    quotient, remainder = divmod(abs(numerator), denominator)
    if remainder * 2 >= denominator:
        quotient += 1
    return -quotient if negative else quotient


def mul_ratio_raw(raw: int, factor: int) -> int:
    """C++ mul_ratio_raw：round(raw * factor / 1e8)。"""
    return div_round_half_away(raw * factor, SCALE)


def _llround_positive(value: float) -> int:
    """C++ std::llround 对正数的行为（half away from zero）。"""
    return int(math.floor(value + 0.5))


def slippage_factor(bps: int, is_buy: bool) -> int:
    """与 C++ Decimal::mul_ratio(1 ± bps/10000) 的因子计算一致（double -> llround）。"""
    ratio = 1.0 + (1.0 if is_buy else -1.0) * float(bps) / 10000.0
    return _llround_positive(ratio * float(SCALE))


def fee_factor(fee_bps: int) -> int:
    return _llround_positive((float(fee_bps) / 10000.0) * float(SCALE))


def align_beijing(ts_ns: int, tf_ns: int) -> int:
    cst = ts_ns + CST_OFFSET_NS
    return (cst // tf_ns) * tf_ns - CST_OFFSET_NS


class _QualityGate:
    def __init__(self, max_stale_ns: int = 10_000_000_000, max_gap_ns: int = 300_000_000_000,
                 max_jump_ratio: float = 0.10) -> None:
        self.max_stale_ns = max_stale_ns
        self.max_gap_ns = max_gap_ns
        self.max_jump_ratio = max_jump_ratio
        self.states: dict[str, dict[str, Any]] = {}

    def inspect(self, q: dict[str, Any]) -> int:
        flags = int(q.get("_quality_in", q.get("quality", 0)))
        if int(q.get("volume_lots", 0)) <= 0:
            flags |= FLAG_ZERO_VOLUME
        ts = q["ts"]
        symbol = q["symbol"]
        state = self.states.get(symbol)
        if state is not None:
            if ts == state["last_ts"]:
                flags |= FLAG_DUPLICATE
            elif ts < state["last_ts"]:
                flags |= FLAG_OUT_OF_ORDER
            else:
                if ts - state["last_ts"] > self.max_gap_ns:
                    flags |= FLAG_GAP
                if state["last_price"] > 0:
                    rel = abs(q["last_raw"] - state["last_price"]) / float(state["last_price"])
                    if rel > self.max_jump_ratio:
                        flags |= FLAG_ANOMALOUS_JUMP
                state["last_ts"] = ts
                state["last_price"] = q["last_raw"]
        else:
            self.states[symbol] = {"last_ts": ts, "last_price": q["last_raw"]}
        return flags


class _BarAggregator:
    def __init__(self, tf_ns: int) -> None:
        self.tf_ns = tf_ns
        self.working: dict[str, dict[str, Any]] = {}

    def on_quote(self, q: dict[str, Any]) -> list[dict[str, Any]]:
        if q["quality"] & BLOCKING_FLAGS:
            return []
        period = align_beijing(q["ts"], self.tf_ns)
        closed: list[dict[str, Any]] = []
        symbol = q["symbol"]
        working = self.working.get(symbol)
        if working is not None and working["bar"]["ts"] < period:
            closed.append(working["bar"])
            del self.working[symbol]
            working = None
        if working is None:
            bar = {
                "ts": period,
                "symbol": symbol,
                "open_raw": q["last_raw"],
                "high_raw": q["last_raw"],
                "low_raw": q["last_raw"],
                "close_raw": q["last_raw"],
                "volume_lots": 0,
                "quality": q["quality"],
            }
            self.working[symbol] = {"bar": bar, "first_volume": q["volume_lots"]}
        else:
            bar = working["bar"]
            bar["high_raw"] = max(bar["high_raw"], q["last_raw"])
            bar["low_raw"] = min(bar["low_raw"], q["last_raw"])
            bar["close_raw"] = q["last_raw"]
            bar["volume_lots"] = max(0, q["volume_lots"] - working["first_volume"])
            bar["quality"] |= q["quality"]
        return closed


def _mean_of(bars: list[dict[str, Any]], end: int, window: int) -> int:
    total = 0
    for index in range(end - window, end):
        total += bars[index]["close_raw"]
    return div_round_half_away(total, window)


def _run_fingerprint(decisions: list[dict[str, Any]], fills: list[dict[str, Any]],
                     samples: list[dict[str, Any]],
                     rejections: list[dict[str, Any]]) -> str:
    digest: list[str] = []
    for d in decisions:
        digest.append(
            f"D|{d['decision_id']}|{d['ts']}|{d['symbol']}|{d['action']}|{d['qty']}|"
            f"{d['reason']}|{d['model_version']}\n"
        )
    for f in fills:
        digest.append(
            f"F|{f['decision_id']}|{f['decision_ts']}|{f['ts']}|{f['symbol']}|{f['action']}|"
            f"{f['qty']}|{f['price_raw']}|{f['fee_raw']}|{f['realized_pnl_raw']}\n"
        )
    for s in samples:
        digest.append(
            f"S|{s['sample_id']}|{s['decision_id']}|{s['ts']}|{s['symbol']}|"
            f"{s['fill_price_raw']}|{s['qty']}|{s['reason']}|{s['realized_pnl_raw']}|"
            f"{s['slippage_bps']}|{s['fee_bps']}\n"
        )
    for r in rejections:
        digest.append(f"R|{r['decision_id']}|{r['reason']}\n")
    return hashlib.sha256("".join(digest).encode("utf-8")).hexdigest()


def _to_quotes(quotes: Iterable[dict[str, Any]]) -> list[dict[str, Any]]:
    out: list[dict[str, Any]] = []
    for raw in quotes:
        q = {
            "ts": int(raw["ts"]),
            "symbol": str(raw["symbol"]),
            "last_raw": parse_fixed(raw["last"]),
            "prev_close_raw": parse_fixed(raw["prev_close"]),
            "open_raw": parse_fixed(raw["open"]),
            "high_raw": parse_fixed(raw["high"]),
            "low_raw": parse_fixed(raw["low"]),
            "volume_lots": int(raw["volume_lots"]),
            "turnover_raw": parse_fixed(raw["turnover"]),
            "_quality_in": int(raw.get("quality", 0)),
        }
        out.append(q)
    return out


def run_reference(
    quotes_raw: Iterable[dict[str, Any]],
    *,
    model_version: str,
    params: dict[str, Any],
    initial_cash_raw: int,
    assumptions: dict[str, Any],
    timeframe: str = "m1",
    data_fingerprint: str = "",
    decision_running_at: dict[int, bool] | None = None,
) -> dict[str, Any]:
    """按 C++ 同口径回放给定行情，返回 metrics / trades.csv / 轨迹等。"""
    if timeframe not in TIMEFRAME_NS:
        raise ValueError(f"未知周期: {timeframe}")
    tf_ns = TIMEFRAME_NS[timeframe]

    fast = int(str(params.get("fast", "5")))
    slow = int(str(params.get("slow", "20")))
    lots = int(str(params.get("lots", "100")))
    if fast >= slow:
        fast, slow = 5, 20

    slippage_bps = int(assumptions["slippage_bps"])
    fee_bps = int(assumptions["fee_bps"])
    min_fee_raw = parse_fixed(str(assumptions["min_fee"]))

    quotes = _to_quotes(quotes_raw)
    gate = _QualityGate()
    aggregator = _BarAggregator(tf_ns)

    cash = initial_cash_raw
    realized = 0
    positions: dict[str, dict[str, int]] = {}
    pending: list[dict[str, Any]] = []
    decisions: list[dict[str, Any]] = []
    fills: list[dict[str, Any]] = []
    samples: list[dict[str, Any]] = []
    rejections: list[dict[str, Any]] = []
    closed_by_symbol: dict[str, list[dict[str, Any]]] = {}
    decision_seq = 0
    sample_seq = 0
    equity_points: list[int] = [initial_cash_raw]
    decision_running = True
    bars_count = 0

    def position_qty(symbol: str) -> int:
        pos = positions.get(symbol)
        return 0 if pos is None else pos["qty"]

    def publish(now_ts: int, symbol: str, action: str, qty: int, reason: str) -> None:
        nonlocal decision_seq
        decision_seq += 1
        decision = {
            "decision_id": f"D-{decision_seq}",
            "ts": now_ts,
            "symbol": symbol,
            "action": action,
            "qty": qty,
            "reason": reason,
            "model_version": model_version,
        }
        decisions.append(decision)
        if action != "HOLD":
            pending.append(decision)

    def on_bar(now_ts: int, bar: dict[str, Any]) -> None:
        bars = closed_by_symbol.get(bar["symbol"], [])
        window = slow
        if len(bars) < window + 1:
            return
        last = len(bars)
        fast_now = _mean_of(bars, last, fast)
        slow_now = _mean_of(bars, last, window)
        fast_prev = _mean_of(bars, last - 1, fast)
        slow_prev = _mean_of(bars, last - 1, window)
        held = position_qty(bar["symbol"])
        if fast_prev <= slow_prev and fast_now > slow_now and held == 0:
            reason = (
                f"金叉: MA{fast}={fmt_fixed(fast_now, 4)} 上穿 MA{slow}={fmt_fixed(slow_now, 4)}"
            )
            publish(now_ts, bar["symbol"], "BUY", lots, reason)
        elif fast_prev >= slow_prev and fast_now < slow_now and held > 0:
            reason = (
                f"死叉: MA{fast}={fmt_fixed(fast_now, 4)} 下穿 MA{slow}={fmt_fixed(slow_now, 4)}"
            )
            publish(now_ts, bar["symbol"], "EXIT", 0, reason)

    def equity_raw() -> int:
        total = cash
        for pos in positions.values():
            total += pos["last"] * pos["qty"]
        return total

    for index, quote in enumerate(quotes):
        if decision_running_at is not None and index in decision_running_at:
            decision_running = bool(decision_running_at[index])
            if not decision_running:
                pending.clear()

        flags = gate.inspect(quote)
        quote["quality"] = flags
        if flags & BLOCKING_FLAGS:
            equity_points.append(equity_raw())
            continue

        ts = quote["ts"]
        symbol = quote["symbol"]
        last_raw = quote["last_raw"]

        # 1) 盯市 + 挂起决策成交（严格晚于决策时刻）
        if last_raw > 0 and symbol in positions:
            positions[symbol]["last"] = last_raw

        if decision_running:
            for pending_index, decision in enumerate(pending):
                if decision["symbol"] != symbol:
                    continue
                if ts <= decision["ts"]:
                    continue
                pending.pop(pending_index)
                action = decision["action"]
                qty = int(decision["qty"])
                if action == "EXIT":
                    qty = position_qty(symbol)
                    if qty <= 0:
                        rejections.append(
                            {"decision_id": decision["decision_id"],
                             "reason": "exit_without_position"}
                        )
                        break
                if action == "SELL" and position_qty(symbol) < qty:
                    rejections.append(
                        {"decision_id": decision["decision_id"],
                         "reason": "insufficient_position"}
                    )
                    break

                is_buy = action == "BUY"
                price_raw = mul_ratio_raw(last_raw, slippage_factor(slippage_bps, is_buy))
                fee_raw = mul_ratio_raw(price_raw * qty, fee_factor(fee_bps))
                if fee_raw < min_fee_raw:
                    fee_raw = min_fee_raw
                if is_buy:
                    cost = price_raw * qty + fee_raw
                    if cash < cost:
                        rejections.append(
                            {"decision_id": decision["decision_id"],
                             "reason": "insufficient_cash"}
                        )
                        break

                if is_buy:
                    cash -= cost
                    pos = positions.setdefault(symbol, {"qty": 0, "cost_basis": 0, "last": 0})
                    pos["qty"] += qty
                    pos["cost_basis"] += cost
                    pnl_raw = 0
                else:
                    pos = positions.get(symbol)
                    if pos is None or pos["qty"] < qty:
                        rejections.append(
                            {"decision_id": decision["decision_id"],
                             "reason": "持仓不足"}
                        )
                        break
                    proceeds = price_raw * qty - fee_raw
                    if qty == pos["qty"]:
                        cost_removed = pos["cost_basis"]
                    else:
                        cost_removed = div_round_half_away(pos["cost_basis"] * qty, pos["qty"])
                    pnl_raw = proceeds - cost_removed
                    cash += proceeds
                    realized += pnl_raw
                    pos["qty"] -= qty
                    pos["cost_basis"] -= cost_removed
                    if pos["qty"] == 0:
                        del positions[symbol]

                if last_raw > 0 and symbol in positions:
                    positions[symbol]["last"] = last_raw

                fill = {
                    "decision_id": decision["decision_id"],
                    "decision_ts": decision["ts"],
                    "ts": ts,
                    "symbol": symbol,
                    "action": action,
                    "qty": qty,
                    "price_raw": price_raw,
                    "fee_raw": fee_raw,
                    "realized_pnl_raw": pnl_raw,
                }
                fills.append(fill)

                if action in ("SELL", "EXIT"):
                    sample_seq += 1
                    samples.append(
                        {
                            "sample_id": f"S-{sample_seq}",
                            "decision_id": decision["decision_id"],
                            "ts": ts,
                            "symbol": symbol,
                            "fill_price_raw": price_raw,
                            "qty": qty,
                            "reason": decision["reason"],
                            "slippage_bps": slippage_bps,
                            "fee_bps": fee_bps,
                            "realized_pnl_raw": pnl_raw,
                        }
                    )
                break

        # 2) 聚合封口 Bar 并驱动模型（仅干净行情）
        for bar in aggregator.on_quote(quote):
            bars_count += 1
            closed_by_symbol.setdefault(bar["symbol"], []).append(bar)
            if decision_running:
                on_bar(ts, bar)

        equity_points.append(equity_raw())

    final_cash = cash
    final_equity = equity_points[-1] if equity_points else initial_cash_raw
    total_fee = sum(f["fee_raw"] for f in fills)
    run_fp = _run_fingerprint(decisions, fills, samples, rejections)

    trades_lines = ["decision_id,decision_ts,fill_ts,symbol,action,qty,price,fee,realized_pnl"]
    for f in fills:
        trades_lines.append(
            ",".join(
                [
                    f["decision_id"],
                    str(f["decision_ts"]),
                    str(f["ts"]),
                    f["symbol"],
                    f["action"],
                    str(f["qty"]),
                    fmt_fixed(f["price_raw"], 8),
                    fmt_fixed(f["fee_raw"], 8),
                    fmt_fixed(f["realized_pnl_raw"], 8),
                ]
            )
        )
    trades_csv = "\n".join(trades_lines) + "\n"

    metrics = {
        "initial_cash": fmt_fixed(initial_cash_raw, 8),
        "final_cash": fmt_fixed(final_cash, 8),
        "final_equity": fmt_fixed(final_equity, 8),
        "realized_pnl": fmt_fixed(realized, 8),
        "total_fee": fmt_fixed(total_fee, 8),
        "trades": len(fills),
        "decisions": len(decisions),
        "samples": len(samples),
        "rejections": len(rejections),
        "bars": bars_count,
        "quotes_processed": len(quotes),
        "run_fingerprint": run_fp,
        "data_fingerprint": data_fingerprint,
    }

    return {
        "metrics": metrics,
        "trades_csv": trades_csv,
        "decisions": decisions,
        "fills": fills,
        "samples": samples,
        "rejections": rejections,
        "equity_points": equity_points,
        "final_cash_raw": final_cash,
        "final_equity_raw": final_equity,
        "realized_pnl_raw": realized,
    }
