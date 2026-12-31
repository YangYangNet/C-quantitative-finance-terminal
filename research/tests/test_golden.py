#!/usr/bin/env python3
"""MD-11 黄金对拍：Python 参考实现 ↔ C++ 执行链（trades.csv / metrics.json / 湖指纹）。"""

from __future__ import annotations

import json
import os
import shutil
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

REPO = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(REPO / "research"))

from qft_research.archive import lake_fingerprint, load_experiment, load_jsonl  # noqa: E402
from qft_research.reference import parse_fixed, run_reference  # noqa: E402

FIXTURE = REPO / "tests" / "data" / "ma_cross_65min.txt"
CLI_ARG = sys.argv[1] if len(sys.argv) > 1 else None
if CLI_ARG:
    sys.argv = [sys.argv[0]]


def find_cli() -> str:
    if CLI_ARG:
        return CLI_ARG
    env = os.environ.get("QFT_CLI")
    if env:
        return env
    for preset in ("release", "core-only"):
        candidate = REPO / "build" / preset / "bin" / "qft-cli.exe"
        if candidate.is_file():
            return str(candidate)
    raise FileNotFoundError("未找到 qft-cli.exe")


def run_cli(cli: str, *args: str) -> str:
    proc = subprocess.run(
        [cli, *args],
        cwd=REPO,
        capture_output=True,
        text=True,
        encoding="utf-8",
        errors="replace",
        check=False,
    )
    if proc.returncode != 0:
        raise AssertionError(
            f"qft-cli 失败 rc={proc.returncode}\nargs={args}\nstdout={proc.stdout}\nstderr={proc.stderr}"
        )
    return proc.stdout


class GoldenMatchesCpp(unittest.TestCase):
    def test_reference_matches_cpp_and_lake_fingerprint_stable(self) -> None:
        cli = find_cli()
        tmp_root = REPO / "build" / "unit_tmp"
        tmp_root.mkdir(parents=True, exist_ok=True)
        work = Path(tempfile.mkdtemp(prefix="research_golden_", dir=tmp_root))
        try:
            common = [
                "--symbols",
                "sh600519",
                "--fast",
                "5",
                "--slow",
                "20",
                "--lots",
                "100",
                "--cash",
                "10000000.00",
                "--slippage-bps",
                "2",
                "--fee-bps",
                "3",
                "--min-fee",
                "0.00",
            ]
            exp_root = work / "exp"
            lake_dir = work / "lake"
            out = run_cli(
                cli,
                "sandbox",
                "--file",
                str(FIXTURE),
                *common,
                "--archive-dir",
                str(exp_root),
                "--record-lake",
                str(lake_dir),
            )
            self.assertIn("实验档案 experiment=", out)
            exp_dir = next((exp_root / "experiments").iterdir())
            meta = load_experiment(exp_dir)
            self.assertEqual(meta["symbols"], ["sh600519"])

            fp_before = lake_fingerprint(lake_dir)
            quotes = load_jsonl(exp_dir / "quotes.jsonl")
            reference = run_reference(
                quotes,
                model_version=meta["model_version"],
                params=meta["params"],
                initial_cash_raw=parse_fixed(meta["initial_cash"]),
                assumptions=meta["assumptions"],
                timeframe=meta["timeframe"],
                data_fingerprint=meta["data_fingerprint"],
            )

            cpp_trades = (exp_dir / "trades.csv").read_text(encoding="utf-8")
            self.assertEqual(reference["trades_csv"], cpp_trades)
            cpp_metrics = json.loads((exp_dir / "metrics.json").read_text(encoding="utf-8"))
            self.assertEqual(reference["metrics"], cpp_metrics)
            self.assertEqual(reference["metrics"]["run_fingerprint"], meta["run_fingerprint"])
            self.assertGreaterEqual(len(reference["fills"]), 2)
            exit_fills = [f for f in reference["fills"] if f["action"] in ("SELL", "EXIT")]
            self.assertEqual(len(reference["samples"]), len(exit_fills))
            self.assertEqual(lake_fingerprint(lake_dir), fp_before)

            # 录制回放：同一段 Parquet 湖重放两次，逐笔结果与指纹必须一致。
            run_fps = [meta["run_fingerprint"]]
            replay_ids: list[str] = []
            for index in range(2):
                replay_root = work / f"replay_{index}"
                run_cli(
                    cli,
                    "sandbox",
                    "--lake",
                    str(lake_dir),
                    *common,
                    "--archive-dir",
                    str(replay_root),
                )
                replay_dir = next((replay_root / "experiments").iterdir())
                replay_meta = load_experiment(replay_dir)
                self.assertEqual(replay_meta["run_fingerprint"], meta["run_fingerprint"])
                self.assertEqual(replay_meta["experiment_id"], meta["experiment_id"])
                self.assertEqual(
                    (replay_dir / "trades.csv").read_text(encoding="utf-8"), cpp_trades
                )
                self.assertEqual(replay_meta["lake_fingerprint"], fp_before)
                run_fps.append(replay_meta["run_fingerprint"])
                replay_ids.append(replay_meta["experiment_id"])
            self.assertEqual(len(set(run_fps)), 1)
            self.assertEqual(len(set(replay_ids)), 1)
            self.assertEqual(lake_fingerprint(lake_dir), fp_before)

            # 单笔决策检索与实验档案读取（CLI 入口，只读）。
            decision_out = run_cli(
                cli,
                "decision",
                "--archive-dir",
                str(exp_root),
                "--experiment",
                meta["experiment_id"],
                "--decision",
                "D-2",
            )
            decision = json.loads(decision_out)
            self.assertEqual(decision["status"], "filled")
            self.assertEqual(decision["action"], "EXIT")
            self.assertEqual(decision["sample_id"], "S-1")
            self.assertTrue(decision["price_evidence"]["last"])
            self.assertGreater(len(decision["input_bars"]), 0)
            exp_out = run_cli(
                cli,
                "experiment",
                "--archive-dir",
                str(exp_root),
                "--experiment",
                meta["experiment_id"],
            )
            self.assertEqual(json.loads(exp_out)["experiment_id"], meta["experiment_id"])
        finally:
            shutil.rmtree(work, ignore_errors=True)


if __name__ == "__main__":
    unittest.main(verbosity=2)
