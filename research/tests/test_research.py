#!/usr/bin/env python3
"""研究层测试：留出段隔离、统计判据、完整闭环与候选模型可加载。"""

from __future__ import annotations

import json
import shutil
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

REPO = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(REPO / "research"))

from qft_research.archive import ArchiveError, load_experiment, load_experiment_bundle, validate_experiment  # noqa: E402
from qft_research.guard import HoldoutGuard, HoldoutViolation, SegmentedQuotes  # noqa: E402
from qft_research.stats import (  # noqa: E402
    bonferroni,
    deflated_sharpe_ratio,
    expected_max_sharpe,
    normal_ppf,
    one_sample_t_pvalue,
    probabilistic_sharpe_ratio,
    walk_forward_splits,
)
from qft_research.study import evaluate_holdout, run_study  # noqa: E402

FIXTURE = REPO / "tests" / "data" / "ma_cross_65min.txt"
CLI_ARG = sys.argv[1] if len(sys.argv) > 1 else None
if CLI_ARG:
    sys.argv = [sys.argv[0]]


def find_cli() -> str:
    if CLI_ARG:
        return CLI_ARG
    for preset in ("release", "core-only"):
        candidate = REPO / "build" / preset / "bin" / "qft-cli.exe"
        if candidate.is_file():
            return str(candidate)
    raise FileNotFoundError("未找到 qft-cli.exe")


class HoldoutAndStats(unittest.TestCase):
    def test_holdout_guard_blocks_before_finalize(self) -> None:
        guard = HoldoutGuard()
        with self.assertRaises(HoldoutViolation):
            guard.require("holdout", "optimization")
        self.assertEqual(guard.attempts_blocked, 1)
        summary = guard.summary()
        self.assertTrue(summary["locked_during_optimization"])
        self.assertEqual(summary["optimization_holdout_reads"], 0)
        guard.finalize()
        guard.require("holdout", "evaluation")
        self.assertEqual(guard.summary()["optimization_holdout_reads"], 0)

    def test_statistics_and_edge_verdict(self) -> None:
        self.assertEqual(one_sample_t_pvalue([]), 1.0)
        self.assertEqual(one_sample_t_pvalue([0.01]), 1.0)
        self.assertEqual(one_sample_t_pvalue([-0.01, -0.02, -0.03]), 1.0)
        strong = one_sample_t_pvalue([0.01, 0.012, 0.008, 0.011, 0.009, 0.013])
        self.assertLess(strong, 0.05)
        self.assertAlmostEqual(bonferroni(0.01, 5), 0.05)
        self.assertEqual(bonferroni(0.3, 5), 1.0)

        pnls = [1_000_000] * 8  # 每笔 +0.01（初始资金 1e8）
        report, _ = evaluate_holdout(
            pnls,
            initial_cash_raw=100_000_000,
            final_equity_raw=100_800_000,
            equity_points=[100_000_000, 100_800_000],
            trials=1,
            alpha=0.05,
            min_trades=5,
            slippage_results=[(2, 100_800_000, 8), (10, 100_700_000, 8)],
        )
        # 方差为 0 时 t 检验无法拒绝原假设，必须判 no_edge，不能虚报有效。
        self.assertEqual(report["conclusion"], "no_edge")
        self.assertEqual(report["verdict"], "本轮无有效 edge")

        varied = [1_000_000, 1_200_000, 800_000, 1_100_000, 900_000, 1_050_000]
        report_edge, _ = evaluate_holdout(
            varied,
            initial_cash_raw=100_000_000,
            final_equity_raw=101_050_000,
            equity_points=[100_000_000, 101_050_000],
            trials=1,
            alpha=0.05,
            min_trades=5,
            slippage_results=[(2, 101_050_000, 6), (10, 100_900_000, 6)],
        )
        self.assertEqual(report_edge["conclusion"], "edge")
        self.assertTrue(report_edge["significant"])

    def test_study_end_to_end_reproducible_and_candidate_loadable(self) -> None:
        cli = find_cli()
        tmp_root = REPO / "build" / "unit_tmp"
        tmp_root.mkdir(parents=True, exist_ok=True)
        work = Path(tempfile.mkdtemp(prefix="research_study_", dir=tmp_root))
        try:
            exp_root = work / "exp"
            proc = subprocess.run(
                [
                    cli,
                    "sandbox",
                    "--file",
                    str(FIXTURE),
                    "--symbols",
                    "sh600519",
                    "--fast",
                    "5",
                    "--slow",
                    "20",
                    "--lots",
                    "100",
                    "--archive-dir",
                    str(exp_root),
                ],
                cwd=REPO,
                capture_output=True,
                text=True,
                encoding="utf-8",
                errors="replace",
                check=False,
            )
            self.assertEqual(proc.returncode, 0, proc.stderr)
            exp_dir = next((exp_root / "experiments").iterdir())

            # MD-06 消费接口：完整性校验通过；篡改行情后指纹不符必须显式报错。
            bundle = load_experiment_bundle(exp_dir)
            self.assertEqual(len(bundle["quotes"]), 65)
            self.assertGreaterEqual(len(bundle["fills"]), 2)
            self.assertEqual(len(bundle["samples"]), len([
                f for f in bundle["fills"] if f["action"] in ("SELL", "EXIT")
            ]))
            tampered = work / "tampered"
            shutil.copytree(exp_dir, tampered)
            qpath = tampered / "quotes.jsonl"
            lines = qpath.read_text(encoding="utf-8").splitlines()
            first = json.loads(lines[0])
            first["last"] = "999.00000000"
            lines[0] = json.dumps(first, ensure_ascii=False, separators=(",", ":"))
            qpath.write_text("\n".join(lines) + "\n", encoding="utf-8", newline="\n")
            with self.assertRaises(ArchiveError):
                validate_experiment(tampered)
            broken = work / "broken"
            shutil.copytree(exp_dir, broken)
            spath = broken / "samples.jsonl"
            sline = json.loads(spath.read_text(encoding="utf-8").splitlines()[0])
            del sline["realized_pnl"]
            spath.write_text(json.dumps(sline, ensure_ascii=False) + "\n", encoding="utf-8")
            with self.assertRaises(ArchiveError):
                validate_experiment(broken)

            # 守卫：直接尝试在定稿前读取留出段必须失败并留痕。
            guard = HoldoutGuard()
            quotes = SegmentedQuotes(exp_dir / "quotes.jsonl", guard)
            with self.assertRaises(HoldoutViolation):
                quotes.load("holdout", "optimization")
            self.assertEqual(guard.attempts_blocked, 1)

            out1 = work / "study1"
            out2 = work / "study2"
            study1 = run_study(
                exp_dir,
                out1,
                fast_grid=[2, 3, 5],
                slow_grid=[4, 6, 10],
                lots_grid=[100],
                min_trades=5,
            )
            study2 = run_study(
                exp_dir,
                out2,
                fast_grid=[2, 3, 5],
                slow_grid=[4, 6, 10],
                lots_grid=[100],
                min_trades=5,
            )
            self.assertEqual(study1, study2)
            for name in ("study.json", "candidate.toml", "holdout_lock.json", "trades.csv", "metrics.json"):
                self.assertEqual((out1 / name).read_text(encoding="utf-8"),
                                 (out2 / name).read_text(encoding="utf-8"), name)

            holdout = study1["holdout"]
            self.assertEqual(holdout["conclusion"], "no_edge")
            self.assertEqual(holdout["verdict"], "本轮无有效 edge")
            self.assertEqual(len(holdout["slippage_sensitivity"]), 2)
            self.assertGreaterEqual(holdout["trials"], 2)
            lock = json.loads((out1 / "holdout_lock.json").read_text(encoding="utf-8"))
            self.assertTrue(lock["locked_during_optimization"])
            self.assertEqual(lock["optimization_holdout_reads"], 0)
            self.assertIn("model_finalized", [e.get("event") for e in lock["events"]])

            # 候选文件直接交给 C++ 执行侧加载运行。
            cand_root = work / "cand_exp"
            proc = subprocess.run(
                [
                    cli,
                    "sandbox",
                    "--file",
                    str(FIXTURE),
                    "--candidate",
                    str(out1 / "candidate.toml"),
                    "--symbols",
                    "sh600519",
                    "--archive-dir",
                    str(cand_root),
                ],
                cwd=REPO,
                capture_output=True,
                text=True,
                encoding="utf-8",
                errors="replace",
                check=False,
            )
            self.assertEqual(proc.returncode, 0, proc.stderr)
            cand_exp = next((cand_root / "experiments").iterdir())
            cand_meta = load_experiment(cand_exp)
            self.assertEqual(cand_meta["model"], "ma_cross")
            self.assertEqual(cand_meta["params"], study1["selected"]["params"])
        finally:
            shutil.rmtree(work, ignore_errors=True)


class DeflatedSharpeAndWalkForwardTest(unittest.TestCase):
    def test_normal_ppf_known_quantiles(self) -> None:
        self.assertAlmostEqual(normal_ppf(0.5), 0.0, places=6)
        self.assertAlmostEqual(normal_ppf(0.975), 1.959964, places=4)
        self.assertAlmostEqual(normal_ppf(0.05), -1.644854, places=4)

    def test_deflated_sharpe_penalizes_trials_and_small_samples(self) -> None:
        strong = 0.30
        one_strong = deflated_sharpe_ratio(strong, n_trials=1, trial_sr_std=0.0, n_obs=500)
        many_strong = deflated_sharpe_ratio(strong, n_trials=100, trial_sr_std=0.05, n_obs=500)
        self.assertGreater(one_strong, many_strong)
        self.assertAlmostEqual(one_strong, probabilistic_sharpe_ratio(strong, 500))
        short = deflated_sharpe_ratio(strong, n_trials=100, trial_sr_std=0.05, n_obs=60)
        self.assertGreater(many_strong, short)
        self.assertAlmostEqual(expected_max_sharpe(1, 0.05), 0.0)

    def test_deflated_sharpe_handles_degenerate_inputs(self) -> None:
        self.assertEqual(deflated_sharpe_ratio(0.1, 10, 0.05, 1), 0.0)
        self.assertEqual(deflated_sharpe_ratio(0.1, 0, 0.05, 100), 0.0)
        self.assertEqual(expected_max_sharpe(10, 0.0), 0.0)

    def test_walk_forward_only_trains_on_past_with_embargo(self) -> None:
        splits = list(walk_forward_splits(100, 5, embargo=5))
        self.assertEqual(len(splits), 4)
        for train, test in splits:
            self.assertTrue(train and test)
            self.assertLess(max(train), min(test))
            self.assertEqual(len(train), min(test) - 5)
            self.assertEqual(test, list(range(test[0], test[0] + len(test))))
        self.assertEqual(splits[0][1], list(range(20, 40)))
        self.assertEqual(splits[-1][1], list(range(80, 100)))
        heavy = list(walk_forward_splits(100, 10, embargo=20))
        self.assertTrue(all(train for train, _ in heavy))
        self.assertEqual(heavy[0][1][0], 30)
        with self.assertRaises(ValueError):
            list(walk_forward_splits(10, 2, embargo=-1))


if __name__ == "__main__":
    unittest.main(verbosity=2)
