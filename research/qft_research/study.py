"""实验 → 回流 → 参数寻优 → 样本外检验（只读实验档案，不回写数据湖）。"""

from __future__ import annotations

import hashlib
import json
from pathlib import Path
from typing import Any, Sequence

from .archive import load_experiment, validate_experiment, write_candidate_toml
from .guard import HoldoutGuard, SegmentedQuotes
from .reference import SCALE, div_round_half_away, fmt_fixed, parse_fixed, run_reference
from .stats import bonferroni, one_sample_t_pvalue


def _write_json(path: Path, payload: Any) -> None:
    path.write_text(
        json.dumps(payload, ensure_ascii=False, indent=2) + "\n",
        encoding="utf-8",
        newline="\n",
    )


def _ratio_fixed(numerator: int, denominator: int, decimals: int = 8) -> str:
    if denominator == 0:
        raise ValueError("denominator must be non-zero")
    if denominator < 0:
        numerator, denominator = -numerator, -denominator
    scale = 10**decimals
    return _format_scaled(div_round_half_away(numerator * scale, denominator), decimals)


def _format_scaled(scaled: int, decimals: int) -> str:
    negative = scaled < 0
    magnitude = abs(scaled)
    base = 10**decimals
    whole, frac = divmod(magnitude, base)
    if decimals == 0:
        return ("-" if negative else "") + str(whole)
    return ("-" if negative else "") + f"{whole}.{frac:0{decimals}d}"


def _max_drawdown(equity_points: Sequence[int]) -> str:
    if not equity_points:
        return "0.00000000"
    peak = equity_points[0]
    worst_num = 0
    worst_den = 1
    for equity in equity_points:
        if equity > peak:
            peak = equity
        if peak > 0:
            drop = peak - equity
            # 比较 drop/peak 与 worst_num/worst_den，全程整数避免浮点误差。
            if drop * worst_den > worst_num * peak:
                worst_num, worst_den = drop, peak
    return _ratio_fixed(worst_num, worst_den, 8)


def _win_rate(pnls: Sequence[int]) -> str:
    if not pnls:
        return "0.00000000"
    wins = sum(1 for pnl in pnls if pnl > 0)
    return _ratio_fixed(wins, len(pnls), 8)


def _net_return(final_equity_raw: int, initial_cash_raw: int) -> tuple[int, str]:
    """返回 (净收益定点整数原始值, 8 位小数字符串)；净收益 = (期末权益 - 初始资金)/初始资金。"""
    if initial_cash_raw == 0:
        raise ValueError("initial_cash 不能为 0")
    raw = div_round_half_away((final_equity_raw - initial_cash_raw) * SCALE, initial_cash_raw)
    return raw, fmt_fixed(raw, 8)


def _grid(values: Sequence[int]) -> list[int]:
    return sorted(set(int(v) for v in values))


def evaluate_holdout(
    pnls_raw: Sequence[int],
    *,
    initial_cash_raw: int,
    final_equity_raw: int,
    equity_points: Sequence[int],
    trials: int,
    alpha: float,
    min_trades: int,
    slippage_results: Sequence[tuple[int, int, int]],
) -> tuple[dict[str, Any], int]:
    """统计判据：返回 holdout 报告与净收益原始值。

    slippage_results: [(bps, final_equity_raw, trades), ...]，至少两档。
    """
    returns = [pnl / float(initial_cash_raw) for pnl in pnls_raw]
    p_value = one_sample_t_pvalue(returns)
    p_adjusted = bonferroni(p_value, trials)
    net_raw, net_str = _net_return(final_equity_raw, initial_cash_raw)
    sensitivity: list[dict[str, Any]] = []
    all_slippage_positive = True
    for bps, eq_raw, trades in slippage_results:
        raw, text = _net_return(eq_raw, initial_cash_raw)
        if raw <= 0:
            all_slippage_positive = False
        sensitivity.append({"slippage_bps": bps, "net_return": text, "trades": trades})
    edge = (
        p_adjusted < alpha
        and net_raw > 0
        and len(pnls_raw) >= min_trades
        and all_slippage_positive
    )
    report = {
        "trades": len(pnls_raw),
        "net_return": net_str,
        "final_equity": fmt_fixed(final_equity_raw, 8),
        "max_drawdown": _max_drawdown(equity_points),
        "win_rate": _win_rate(pnls_raw),
        "p_value": round(p_value, 6),
        "p_value_adjusted": round(p_adjusted, 6),
        "alpha": alpha,
        "trials": trials,
        "min_trades": min_trades,
        "slippage_sensitivity": sensitivity,
        "significant": bool(p_adjusted < alpha),
        "conclusion": "edge" if edge else "no_edge",
        "verdict": "样本外显著有效" if edge else "本轮无有效 edge",
    }
    return report, net_raw


def run_study(
    experiment_dir: str | Path,
    out_dir: str | Path,
    *,
    fast_grid: Sequence[int],
    slow_grid: Sequence[int],
    lots_grid: Sequence[int] = (100,),
    alpha: float = 0.05,
    min_trades: int = 5,
    alt_slippage_bps: int = 10,
) -> dict[str, Any]:
    exp_dir = Path(experiment_dir)
    out = Path(out_dir)
    out.mkdir(parents=True, exist_ok=True)

    validate_experiment(exp_dir)
    meta = load_experiment(exp_dir)
    initial_cash_raw = parse_fixed(meta["initial_cash"])
    assumptions = dict(meta["assumptions"])
    timeframe = str(meta["timeframe"])
    data_fp = str(meta["data_fingerprint"])
    model = "ma_cross"
    model_version = str(meta["model_version"])

    guard = HoldoutGuard()
    segmented = SegmentedQuotes(exp_dir / "quotes.jsonl", guard)

    combos: list[dict[str, int]] = []
    for fast in _grid(fast_grid):
        for slow in _grid(slow_grid):
            for lots in _grid(lots_grid):
                if fast < slow and lots > 0:
                    combos.append({"fast": fast, "slow": slow, "lots": lots})
    if not combos:
        raise ValueError("搜索空间为空（需要 fast < slow 且 lots > 0）")

    train_quotes = segmented.load("train", "optimization")
    validation_quotes = segmented.load("validation", "optimization")

    trials_out: list[dict[str, Any]] = []
    scored: list[tuple[int, int, int, int, int, int, dict[str, int]]] = []
    for combo in combos:
        params = {k: str(v) for k, v in combo.items()}
        train_ref = run_reference(
            train_quotes,
            model_version=model_version,
            params=params,
            initial_cash_raw=initial_cash_raw,
            assumptions=assumptions,
            timeframe=timeframe,
            data_fingerprint=data_fp,
        )
        val_ref = run_reference(
            validation_quotes,
            model_version=model_version,
            params=params,
            initial_cash_raw=initial_cash_raw,
            assumptions=assumptions,
            timeframe=timeframe,
            data_fingerprint=data_fp,
        )
        train_net_raw, train_net = _net_return(train_ref["final_equity_raw"], initial_cash_raw)
        val_net_raw, val_net = _net_return(val_ref["final_equity_raw"], initial_cash_raw)
        trials_out.append(
            {
                "fast": combo["fast"],
                "slow": combo["slow"],
                "lots": combo["lots"],
                "train_trades": len(train_ref["fills"]),
                "train_net_return": train_net,
                "validation_trades": len(val_ref["fills"]),
                "validation_net_return": val_net,
                "selected": False,
            }
        )
        scored.append(
            (
                -val_ref["final_equity_raw"],
                -train_ref["final_equity_raw"],
                combo["fast"],
                combo["slow"],
                combo["lots"],
                val_net_raw,
                combo,
            )
        )

    scored.sort(key=lambda item: item[:5])
    selected_combo = scored[0][6]
    for entry in trials_out:
        if (
            entry["fast"] == selected_combo["fast"]
            and entry["slow"] == selected_combo["slow"]
            and entry["lots"] == selected_combo["lots"]
        ):
            entry["selected"] = True
            break

    selected_params = {k: str(v) for k, v in selected_combo.items()}

    # 定稿：此后才允许读取留出段一次。
    guard.finalize()
    holdout_quotes = segmented.load("holdout", "evaluation")

    main_ref = run_reference(
        holdout_quotes,
        model_version=model_version,
        params=selected_params,
        initial_cash_raw=initial_cash_raw,
        assumptions=assumptions,
        timeframe=timeframe,
        data_fingerprint=data_fp,
    )

    alt_bps = int(alt_slippage_bps)
    if alt_bps == int(assumptions["slippage_bps"]):
        alt_bps = int(assumptions["slippage_bps"]) + 8
    alt_assumptions = dict(assumptions)
    alt_assumptions["slippage_bps"] = alt_bps
    alt_ref = run_reference(
        holdout_quotes,
        model_version=model_version,
        params=selected_params,
        initial_cash_raw=initial_cash_raw,
        assumptions=alt_assumptions,
        timeframe=timeframe,
        data_fingerprint=data_fp,
    )

    pnls = [f["realized_pnl_raw"] for f in main_ref["fills"]]
    trials_count = len(combos)
    holdout_report, _ = evaluate_holdout(
        pnls,
        initial_cash_raw=initial_cash_raw,
        final_equity_raw=main_ref["final_equity_raw"],
        equity_points=main_ref["equity_points"],
        trials=trials_count,
        alpha=alpha,
        min_trades=min_trades,
        slippage_results=[
            (int(assumptions["slippage_bps"]), main_ref["final_equity_raw"], len(main_ref["fills"])),
            (alt_bps, alt_ref["final_equity_raw"], len(alt_ref["fills"])),
        ],
    )

    search_space = {
        "fast": _grid(fast_grid),
        "slow": _grid(slow_grid),
        "lots": _grid(lots_grid),
        "trials": trials_count,
    }
    study_identity = {
        "experiment_id": meta["experiment_id"],
        "data_fingerprint": data_fp,
        "search_space": search_space,
        "split": segmented.split,
    }
    study_id = hashlib.sha256(
        json.dumps(study_identity, ensure_ascii=False, sort_keys=True).encode("utf-8")
    ).hexdigest()[:16]

    lock_summary = guard.summary()
    study = {
        "schema_version": 1,
        "study_id": study_id,
        "input": {
            "experiment_id": meta["experiment_id"],
            "data_fingerprint": data_fp,
            "split": segmented.split,
        },
        "search_space": search_space,
        "trials": trials_out,
        "selected": {
            "model": model,
            "params": selected_params,
            "candidate_file": "candidate.toml",
        },
        "holdout": holdout_report,
        "holdout_lock": lock_summary,
    }

    _write_json(out / "study.json", study)
    _write_json(out / "holdout_lock.json", lock_summary)
    write_candidate_toml(out / "candidate.toml", model, selected_params)
    (out / "trades.csv").write_text(main_ref["trades_csv"], encoding="utf-8", newline="\n")
    _write_json(out / "metrics.json", main_ref["metrics"])
    return study
