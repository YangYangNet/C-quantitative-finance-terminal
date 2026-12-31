"""留出段隔离守卫：定稿前任何读取留出段的尝试都会被拦截并记录。"""

from __future__ import annotations

import re
from pathlib import Path
from typing import Any

_TS_PREFIX = re.compile(r'^\{"ts":"(\d+)"')


class HoldoutViolation(RuntimeError):
    """在模型定稿前试图读取留出段。"""


class HoldoutGuard:
    def __init__(self) -> None:
        self.locked = True
        self.attempts_blocked = 0
        self.events: list[dict[str, Any]] = []

    def require(self, segment: str, phase: str) -> None:
        if segment != "holdout":
            self.events.append({"segment": segment, "phase": phase, "allowed": True})
            return
        if self.locked:
            self.attempts_blocked += 1
            self.events.append({"segment": "holdout", "phase": phase, "allowed": False})
            self.events.append({"event": "holdout_access_blocked", "phase": phase})
            raise HoldoutViolation("模型与参数尚未定稿，禁止读取留出段")
        self.events.append({"segment": "holdout", "phase": phase, "allowed": True})

    def finalize(self) -> None:
        self.locked = False
        self.events.append({"event": "model_finalized"})

    def optimization_holdout_reads(self) -> int:
        return sum(
            1
            for e in self.events
            if e.get("segment") == "holdout"
            and e.get("allowed") is True
            and e.get("phase") == "optimization"
        )

    def summary(self) -> dict[str, Any]:
        return {
            "locked_during_optimization": True,
            "optimization_holdout_reads": self.optimization_holdout_reads(),
            "attempts_blocked": self.attempts_blocked,
            "events": self.events,
        }


class SegmentedQuotes:
    """按时间切分 quotes.jsonl；优化阶段只解码训练/验证段，留出段先由守卫拦截。

    第一遍仅从每行前缀提取 ts（不解码价格字段），第二遍只解析被允许的段。
    """

    def __init__(self, quotes_path: str | Path, guard: HoldoutGuard) -> None:
        self.path = Path(quotes_path)
        self.guard = guard
        if not self.path.is_file():
            raise FileNotFoundError(f"缺少行情文件: {self.path}")
        stamps: list[int] = []
        with self.path.open("r", encoding="utf-8") as handle:
            for line_no, line in enumerate(handle, 1):
                if not line.strip():
                    continue
                match = _TS_PREFIX.match(line)
                if not match:
                    raise ValueError(f"{self.path}:{line_no} 行情行缺少前缀 ts")
                stamps.append(int(match.group(1)))
        unique = sorted(set(stamps))
        if len(unique) < 4:
            raise ValueError("行情时间点不足，无法切分训练/验证/留出段")
        n = len(unique)
        cut_train = max(1, min(n - 2, int(n * 0.50)))
        cut_val = max(cut_train + 1, min(n - 1, int(n * 0.75)))
        self._cuts = (unique[0], unique[cut_train], unique[cut_val], unique[-1] + 1)
        self.split = {
            "train": {"from_ts": str(unique[0]), "to_ts": str(unique[cut_train - 1])},
            "validation": {
                "from_ts": str(unique[cut_train]),
                "to_ts": str(unique[cut_val - 1]),
            },
            "holdout": {"from_ts": str(unique[cut_val]), "to_ts": str(unique[-1])},
        }
        self._ranges = {
            "train": (unique[0], unique[cut_train]),
            "validation": (unique[cut_train], unique[cut_val]),
            "holdout": (unique[cut_val], unique[-1] + 1),
        }

    def load(self, segment: str, phase: str) -> list[dict[str, Any]]:
        import json

        if segment not in self._ranges:
            raise ValueError(f"未知数据段: {segment}")
        self.guard.require(segment, phase)
        lo, hi = self._ranges[segment]
        records: list[dict[str, Any]] = []
        with self.path.open("r", encoding="utf-8") as handle:
            for line in handle:
                text = line.strip()
                if not text:
                    continue
                match = _TS_PREFIX.match(text)
                if not match:
                    raise ValueError("行情行缺少前缀 ts")
                ts = int(match.group(1))
                if lo <= ts < hi:
                    records.append(json.loads(text))
        return records
