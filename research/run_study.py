#!/usr/bin/env python3
"""研究层入口：消费实验档案 → 参数寻优 → 留出段样本外评估。"""

from __future__ import annotations

import argparse
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))

from qft_research.study import run_study  # noqa: E402


def _ints(text: str) -> list[int]:
    return [int(part) for part in text.split(",") if part.strip()]


def main() -> int:
    parser = argparse.ArgumentParser(description="QFT 研究层：参数寻优与样本外证伪")
    parser.add_argument("--experiment-dir", required=True, help="API-10 实验档案目录（只读）")
    parser.add_argument("--out", required=True, help="研究报告输出目录")
    parser.add_argument("--fast-grid", default="3,5,8")
    parser.add_argument("--slow-grid", default="10,20,30")
    parser.add_argument("--lots-grid", default="100")
    parser.add_argument("--alpha", type=float, default=0.05)
    parser.add_argument("--min-trades", type=int, default=5)
    parser.add_argument("--alt-slippage-bps", type=int, default=10)
    args = parser.parse_args()

    try:
        study = run_study(
            args.experiment_dir,
            args.out,
            fast_grid=_ints(args.fast_grid),
            slow_grid=_ints(args.slow_grid),
            lots_grid=_ints(args.lots_grid),
            alpha=args.alpha,
            min_trades=args.min_trades,
            alt_slippage_bps=args.alt_slippage_bps,
        )
    except Exception as exc:  # noqa: BLE001 - CLI 显式报错退出
        print(f"研究失败: {exc}", file=sys.stderr)
        return 2
    holdout = study["holdout"]
    print(
        f"study={study['study_id']} selected={study['selected']['params']} "
        f"trades={holdout['trades']} net_return={holdout['net_return']} "
        f"p_adj={holdout['p_value_adjusted']} conclusion={holdout['conclusion']} "
        f"verdict={holdout['verdict']}"
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
