"""数据湖只读访问器（ADR-039）。

研究层与主程序唯一交接面是 Parquet 数据湖。此类刻意不提供任何写接口：
写入只能由 qft-cli 等 C++ 工具完成，研究层只能通过指纹快照证明自己没动过湖。
"""

from __future__ import annotations

import hashlib
from dataclasses import dataclass
from pathlib import Path


class ResearchDependencyMissing(RuntimeError):
    """可选研究依赖未安装；绝不静默降级成假数据。"""


class LakeFingerprintChanged(RuntimeError):
    """研究过程中数据湖被改动，违反只读约定。"""


@dataclass(frozen=True)
class ReadOnlyLake:
    """只读数据湖视图。构造不创建目录，也不缓存可变内容。"""

    root: Path

    def parquet_files(self) -> list[Path]:
        if not self.root.is_dir():
            return []
        return sorted(p for p in self.root.rglob("*.parquet") if p.is_file())

    def fingerprint(self) -> tuple[tuple[str, int, str, int], ...]:
        """记录湖内每个文件的相对路径、大小、SHA-256 与 mtime_ns。"""
        if not self.root.is_dir():
            return ()
        entries: list[tuple[str, int, str, int]] = []
        for path in sorted(p for p in self.root.rglob("*") if p.is_file()):
            digest = hashlib.sha256()
            with path.open("rb") as handle:
                for chunk in iter(lambda: handle.read(1024 * 1024), b""):
                    digest.update(chunk)
            stat = path.stat()
            entries.append(
                (path.relative_to(self.root).as_posix(), stat.st_size, digest.hexdigest(), stat.st_mtime_ns)
            )
        return tuple(entries)

    def assert_unchanged(self, before: tuple[tuple[str, int, str, int], ...]) -> None:
        after = self.fingerprint()
        if after != before:
            raise LakeFingerprintChanged(
                f"数据湖在研究期间被改动：before={len(before)} files, after={len(after)} files"
            )
