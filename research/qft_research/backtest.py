"""与 C++ MaCrossStrategy + run_backtest 同口径的纯标准库参考实现（ADR-039）。

用途不是替代 C++ 引擎，而是给离线研究提供一条可逐字段对拍的独立参照：
若本文件的口径与 qft-cli 出现分歧，黄金用例会红，分歧必须先被解释清楚。
全程整数定点（1e-8），舍入规则与 qft::core::mul_ratio_raw / Decimal::to_string 一致。
"""

from __future__ import annotations

import json
import math
from dataclasses import dataclass
from typing import Any

SCALE = 100_000_000
INT64_MAX = (1 << 63) - 1
INT64_MIN = -(1 << 63)


def signed_saturate(value: int) -> int:
    return max(INT64_MIN, min(INT64_MAX, value))


def mul_fixed8(a: int, b: int) -> int:
    """round(a*b/1e8)，half away from zero，128 位中间量（Python 整数天然无溢出）。"""
    if a == 0 or b == 0:
        return 0
    product = abs(a) * abs(b)
    quotient = (product + SCALE // 2) // SCALE
    value = quotient if (a < 0) == (b < 0) else -quotient
    return signed_saturate(value)


def llround_positive(value: float) -> int:
    """对应 std::llround 的非负输入分支（half away from zero）。"""
    return int(math.floor(value + 0.5))


def decimal_str(raw: int, digits: int) -> str:
    """对应 qft::core::Decimal::to_string(digits)。"""
    digits = max(0, min(8, digits))
    factor = 10 ** (8 - digits)
    quotient = raw // factor
    remainder = raw - quotient * factor
    scaled = quotient
    if abs(remainder) * 2 >= factor:
        scaled += -1 if raw < 0 else 1
    negative = scaled < 0
    magnitude = abs(scaled)
    base = 10 ** digits
    whole, frac = divmod(magnitude, base)
    prefix = "-" if negative else ""
    if digits == 0:
        return f"{prefix}{whole}"
    return f"{prefix}{whole}.{frac:0{digits}d}"


def iso8601(ns: int) -> str:
    """对应 qft::storage::format_timestamp_ns。"""
    seconds, sub = divmod(ns, 1_000_000_000)
    days, rem = divmod(seconds, 86400)
    # civil-from-days（Howard Hinnant 算法，与 std::chrono::year_month_day 同历法）。
    z = days + 719468
    era = (z if z >= 0 else z - 146096) // 146097
    doe = z - era * 146097
    yoe = (doe - doe // 1460 + doe // 36524 - doe // 146096) // 365
    y = yoe + era * 400
    doy = doe - (365 * yoe + yoe // 4 - yoe // 100)
    mp = (5 * doy + 2) // 153
    d = doy - (153 * mp + 2) // 5 + 1
    m = mp + 3 if mp < 10 else mp - 9
    if m <= 2:
        y += 1
    hour, rem = divmod(rem, 3600)
    minute, second = divmod(rem, 60)
    return f"{y:04d}-{m:02d}-{d:02d}T{hour:02d}:{minute:02d}:{second:02d}.{sub:09d}Z"


def number(value: float) -> str:
    """对应 report.cpp 的 number(double)：std::fixed << setprecision(8)。"""
    value = value if math.isfinite(value) else 0.0
    return f"{value:.8f}"


@dataclass(frozen=True)
class Config:
    fast: int = 3
    slow: int = 8
    cash_yuan: int = 1_000_000
    fee_rate: float = 0.0005
    slippage_bps: int = 2
    quantity_step_raw: int = 10_000
    min_notional_raw: int = 10 * SCALE
    cash_reserve_ratio: float = 0.01
    max_pending_bars: int = 1


@dataclass
class Pending:
    target_long: bool
    signal_ts: int
    signal_bar: int
    age_bars: int = 0


class ReferenceBacktest:
    """事件循环、撮合、会计与指标口径逐条对齐 libs/engine。"""

    def __init__(self, config: Config) -> None:
        self.config = config
        self.cash = config.cash_yuan * SCALE
        self.initial_cash = self.cash
        self.position = 0
        self.entry_price = 0
        self.entry_fee = 0
        self.peak_equity = self.initial_cash
        self.last_equity = self.initial_cash
        self.last_valid_price = 0
        self.max_drawdown = 0.0
        self.total_fee_raw = 0
        self.trades: list[dict[str, Any]] = []
        self.equity_curve: list[tuple[int, int]] = []
        self.bars_processed = 0
        self.invalid_bars = 0
        self.lookahead_violations = 0
        self.expired_orders = 0
        self.expired_insufficient_cash = 0
        self.expired_invalid_price = 0
        self.expired_already_held = 0
        self.ended_reason = "end_of_feed"
        self.termination_bar = 0
        self.pending: Pending | None = None
        self.bars_seen = 0
        self.fast_sum = 0.0
        self.slow_sum = 0.0
        self.close_window: list[int] = []

    def _apply_slippage(self, price_raw: int, buy: bool) -> int:
        bps = self.config.slippage_bps
        if price_raw <= 0 or bps <= 0:
            return price_raw
        ratio = 1.0 + bps / 10000.0 if buy else 1.0 - bps / 10000.0
        if ratio <= 0.0:
            return 0
        return mul_fixed8(price_raw, llround_positive(ratio * SCALE))

    def _on_bar_strategy(self, bar: dict[str, int], current_long: bool) -> bool:
        """返回是否产生目标变化。"""
        close = bar["close"]
        self.fast_sum += float(close)
        self.slow_sum += float(close)
        if self.bars_seen >= self.config.fast:
            self.fast_sum -= float(self.close_window[self.bars_seen - self.config.fast])
        if self.bars_seen >= self.config.slow:
            self.slow_sum -= float(self.close_window[self.bars_seen - self.config.slow])
        self.close_window.append(close)
        self.bars_seen += 1
        if self.bars_seen < self.config.slow:
            return False
        fast = self.fast_sum / float(self.config.fast)
        slow = self.slow_sum / float(self.config.slow)
        return (fast > slow and not current_long) or (fast < slow and current_long)

    def _fill_on_open(self, bar: dict[str, int], fill_bar: int) -> tuple[dict[str, Any] | None, str | None]:
        pending = self.pending
        assert pending is not None
        buy = pending.target_long
        price_raw = self._apply_slippage(bar["open"], buy)
        slippage_raw = price_raw - bar["open"] if buy else bar["open"] - price_raw
        fill: dict[str, Any] = {
            "signal_ts": pending.signal_ts,
            "fill_ts": bar["ts"],
            "signal_bar": pending.signal_bar,
            "fill_bar": fill_bar,
            "buy": buy,
            "price_raw": price_raw,
            "quantity_raw": 0,
            "fee_raw": 0,
            "pnl_raw": 0,
            "entry_price_raw": price_raw if buy else self.entry_price,
            "slippage_raw": slippage_raw,
        }
        if fill["fill_ts"] <= fill["signal_ts"]:
            return fill, None
        fee_factor = llround_positive(min(max(self.config.fee_rate, 0.0), 0.9999) * SCALE)
        if buy:
            if self.position != 0:
                return None, "already_held"
            if price_raw <= 0:
                return None, "invalid_price"
            if self.cash <= 0 or self.cash < self.config.min_notional_raw:
                return None, "insufficient_cash"
            reserve = min(max(self.config.cash_reserve_ratio, 0.0), 0.5)
            budget = self.cash - llround_positive(float(self.cash) * reserve)
            if budget <= 0:
                return None, "insufficient_cash"
            step = self.config.quantity_step_raw if self.config.quantity_step_raw > 0 else 10_000
            price_with_fee = signed_saturate(price_raw + mul_fixed8(price_raw, fee_factor))
            cost_per_step = mul_fixed8(price_with_fee, step)
            if cost_per_step <= 0:
                return None, "invalid_price"
            steps = budget // cost_per_step
            if steps <= 0:
                return None, "insufficient_cash"
            while steps > 0:
                qty = signed_saturate(steps * step)
                notional = mul_fixed8(price_raw, qty)
                fee = mul_fixed8(notional, fee_factor)
                if signed_saturate(notional + fee) <= self.cash:
                    break
                steps -= 1
            if steps <= 0 or qty <= 0:
                return None, "insufficient_cash"
            fill["quantity_raw"] = qty
            fill["fee_raw"] = fee
            return fill, None

        if self.position <= 0:
            return None, "already_held"
        if price_raw <= 0:
            return None, "invalid_price"
        qty = self.position
        notional = mul_fixed8(price_raw, qty)
        fee = mul_fixed8(notional, fee_factor)
        entry_notional = mul_fixed8(self.entry_price, qty)
        pnl = signed_saturate(
            signed_saturate(notional - entry_notional)
            - signed_saturate(self.entry_fee + fee)
        )
        fill["quantity_raw"] = qty
        fill["fee_raw"] = fee
        fill["pnl_raw"] = pnl
        return fill, None

    def run(self, bars: list[dict[str, int]]) -> tuple[str, str]:
        for bar in bars:
            self.bars_processed += 1
            valid_open = bar["open"] > 0
            valid_close = bar["close"] > 0
            if not valid_open or not valid_close:
                self.invalid_bars += 1

            rejection: str | None = None
            stop_lookahead = False
            stop_insufficient = False
            fill: dict[str, Any] | None = None
            if self.pending is not None and valid_open:
                fill, rejection = self._fill_on_open(bar, self.bars_processed)
                if fill is not None:
                    if fill["fill_ts"] <= fill["signal_ts"]:
                        self.lookahead_violations += 1
                        stop_lookahead = True
                    else:
                        qty = fill["quantity_raw"]
                        notional = mul_fixed8(fill["price_raw"], qty)
                        if fill["buy"]:
                            self.cash = signed_saturate(
                                self.cash - signed_saturate(notional + fill["fee_raw"])
                            )
                            self.position = qty
                            self.entry_price = fill["price_raw"]
                            self.entry_fee = fill["fee_raw"]
                        else:
                            self.cash = signed_saturate(
                                self.cash + signed_saturate(notional - fill["fee_raw"])
                            )
                            entry_notional = mul_fixed8(fill["entry_price_raw"], qty)
                            self.position = 0
                            self.entry_price = 0
                            self.entry_fee = 0
                        self.trades.append(fill)
                        self.total_fee_raw = signed_saturate(self.total_fee_raw + fill["fee_raw"])
                        self.pending = None
            elif self.pending is not None and not valid_open:
                rejection = "invalid_price"

            if self.pending is not None:
                self.pending.age_bars += 1
                if rejection == "insufficient_cash":
                    self.expired_orders += 1
                    self.expired_insufficient_cash += 1
                    self.pending = None
                    stop_insufficient = True
                elif self.config.max_pending_bars > 0 and self.pending.age_bars >= self.config.max_pending_bars:
                    self.pending = None
                    self.expired_orders += 1
                    if rejection == "invalid_price":
                        self.expired_invalid_price += 1
                    elif rejection == "already_held":
                        self.expired_already_held += 1

            if valid_close and not stop_lookahead and not stop_insufficient:
                self.last_valid_price = bar["close"]
                current_long = self.position != 0
                changed = self._on_bar_strategy(bar, current_long)
                if changed:
                    self.pending = Pending(
                        target_long=not current_long,
                        signal_ts=bar["ts"],
                        signal_bar=self.bars_processed,
                    )

            mark_price = bar["close"] if valid_close else self.last_valid_price
            equity = signed_saturate(self.cash + mul_fixed8(mark_price, self.position))
            self.equity_curve.append((bar["ts"], equity))
            self.last_equity = equity
            self.peak_equity = max(self.peak_equity, equity)
            if self.peak_equity > 0:
                drawdown = 1.0 - float(equity) / float(self.peak_equity)
                self.max_drawdown = max(self.max_drawdown, max(0.0, drawdown))

            if stop_lookahead:
                self.ended_reason = "lookahead_violation"
                self.termination_bar = self.bars_processed
                break
            if stop_insufficient:
                self.ended_reason = "insufficient_cash"
                self.termination_bar = self.bars_processed
                break
            sat_limit = INT64_MAX // 2
            if self.cash >= sat_limit or equity >= sat_limit:
                self.ended_reason = "arithmetic_saturated"
                self.termination_bar = self.bars_processed
                break

        final_equity = self.initial_cash if self.bars_processed == 0 else self.last_equity
        return self._trades_csv(), self._metrics_json(final_equity)

    def _trades_csv(self) -> str:
        lines = ["signal_bar,signal_ts,fill_bar,fill_ts,side,quantity,price,fee,pnl,entry_price,slippage"]
        for t in self.trades:
            lines.append(
                ",".join(
                    [
                        str(t["signal_bar"]),
                        iso8601(t["signal_ts"]),
                        str(t["fill_bar"]),
                        iso8601(t["fill_ts"]),
                        "buy" if t["buy"] else "sell",
                        decimal_str(t["quantity_raw"], 8),
                        decimal_str(t["price_raw"], 8),
                        decimal_str(t["fee_raw"], 8),
                        decimal_str(t["pnl_raw"], 8),
                        decimal_str(t["entry_price_raw"], 8),
                        decimal_str(t["slippage_raw"], 8),
                    ]
                )
            )
        return "\n".join(lines) + "\n"

    def _metrics_json(self, final_equity: int) -> str:
        initial = float(self.initial_cash)
        final = float(final_equity)
        total_return = final / initial - 1.0 if initial > 0 else 0.0
        gross_profit = 0.0
        gross_loss = 0.0
        total_notional = 0.0
        trade_count = win_count = loss_count = 0
        for t in self.trades:
            total_notional += abs(float(mul_fixed8(t["price_raw"], t["quantity_raw"])))
            if t["buy"]:
                continue
            trade_count += 1
            pnl = float(t["pnl_raw"])
            if pnl > 0:
                win_count += 1
                gross_profit += pnl
            elif pnl < 0:
                loss_count += 1
                gross_loss += -pnl
        win_rate = win_count / trade_count if trade_count > 0 else 0.0
        profit_factor = gross_profit / gross_loss if gross_loss > 0 else 0.0
        payoff_ratio = (
            (gross_profit / win_count) / (gross_loss / loss_count)
            if gross_loss > 0 and loss_count > 0
            else 0.0
        )
        turnover = total_notional / initial if initial > 0 else 0.0
        fee_ratio = float(self.total_fee_raw) / initial if initial > 0 else 0.0
        duration_days = 0.0
        cagr_available = False
        cagr = 0.0
        if self.equity_curve:
            start_ns = float(self.equity_curve[0][0])
            end_ns = float(self.equity_curve[-1][0])
            duration_days = max(0.0, (end_ns - start_ns) / 1e9 / 86400.0)
            terminated = self.ended_reason != "end_of_feed" or self.lookahead_violations > 0
            if not terminated and duration_days >= 1.0 and initial > 0 and final > 0:
                cagr = (final / initial) ** (1.0 / (duration_days / 365.0)) - 1.0
                cagr_available = True
        note_text = (
            "look-ahead violation: trades filled at or before signal ts; CAGR invalid"
            if self.ended_reason == "lookahead_violation"
            else (
                "insufficient cash or quantity below step: trading stopped early; CAGR invalid"
                if self.ended_reason == "insufficient_cash"
                else "run terminated before full feed; CAGR is not meaningful"
            )
        )
        # 值为原始 JSON 字面量片段，键顺序与 report.cpp 一致，便于逐字符对拍。
        payload = [
            ("schema_version", "2"),
            ("initial_equity", decimal_str(self.initial_cash, 2)),
            ("final_equity", decimal_str(final_equity, 2)),
            ("total_return", number(total_return)),
            ("cagr", number(cagr) if cagr_available else "null"),
            ("cagr_note", "null" if cagr_available else json.dumps(note_text)),
            ("max_drawdown", number(self.max_drawdown)),
            ("trade_count", str(trade_count)),
            ("win_count", str(win_count)),
            ("loss_count", str(loss_count)),
            ("win_rate", number(win_rate)),
            ("profit_factor", number(profit_factor) if profit_factor > 0 else "null"),
            ("payoff_ratio", number(payoff_ratio) if payoff_ratio > 0 else "null"),
            ("turnover", number(turnover)),
            ("fee_ratio", number(fee_ratio)),
            ("duration_days", number(duration_days)),
            ("bars_processed", str(self.bars_processed)),
            ("invalid_bars", str(self.invalid_bars)),
            ("lookahead_violations", str(self.lookahead_violations)),
            ("expired_orders", str(self.expired_orders)),
            ("expired_insufficient_cash", str(self.expired_insufficient_cash)),
            ("expired_invalid_price", str(self.expired_invalid_price)),
            ("expired_already_held", str(self.expired_already_held)),
            ("ended_reason", json.dumps(self.ended_reason)),
            ("termination_bar", str(self.termination_bar)),
        ]
        lines = [f'  "{key}": {literal}' for key, literal in payload]
        return "{\n" + ",\n".join(lines) + "\n}\n"


def run_reference_backtest(bars: list[dict[str, int]], config: Config | None = None) -> tuple[str, str]:
    return ReferenceBacktest(config or Config()).run(bars)
