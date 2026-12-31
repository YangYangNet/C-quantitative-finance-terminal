"""实验档案只读访问、数据湖指纹与候选模型文件输出。"""

from __future__ import annotations

import hashlib
import json
from pathlib import Path
from typing import Any


class ArchiveError(RuntimeError):
    """实验档案缺失或格式不合法。"""


def load_experiment(experiment_dir: str | Path) -> dict[str, Any]:
    """只读读取 experiment.json（API-10）。"""
    path = Path(experiment_dir) / "experiment.json"
    if not path.is_file():
        raise ArchiveError(f"缺少实验档案: {path}")
    meta = json.loads(path.read_text(encoding="utf-8"))
    if meta.get("schema_version") != 1:
        raise ArchiveError(f"不支持的实验档案版本: {meta.get('schema_version')}")
    for key in (
        "experiment_id",
        "data_fingerprint",
        "model",
        "model_version",
        "params",
        "initial_cash",
        "assumptions",
        "timeframe",
        "run_fingerprint",
    ):
        if key not in meta:
            raise ArchiveError(f"实验档案缺少字段: {key}")
    return meta


def load_jsonl(path: Path) -> list[dict[str, Any]]:
    if not path.is_file():
        raise ArchiveError(f"缺少档案文件: {path}")
    records: list[dict[str, Any]] = []
    with path.open("r", encoding="utf-8") as handle:
        for line_no, line in enumerate(handle, 1):
            text = line.strip()
            if not text:
                continue
            try:
                records.append(json.loads(text))
            except json.JSONDecodeError as exc:
                raise ArchiveError(f"{path}:{line_no} JSON 解析失败: {exc}") from exc
    return records


def _sha256_file(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as handle:
        while True:
            chunk = handle.read(1 << 20)
            if not chunk:
                break
            digest.update(chunk)
    return digest.hexdigest()


def lake_fingerprint(lake_dir: str | Path) -> str:
    """按 C++ ParquetLake::fingerprint 口径计算目录指纹（只读，纯标准库）。"""
    root = Path(lake_dir)
    if not root.exists():
        raise ArchiveError(f"数据湖目录不存在: {root}")
    files = sorted(
        path.relative_to(root).as_posix()
        for path in root.rglob("*.parquet")
        if path.is_file()
    )
    manifest = bytearray()
    for rel in files:
        manifest.extend(rel.encode("utf-8"))
        manifest.append(0)
        manifest.extend(_sha256_file(root / rel).encode("ascii"))
        manifest.append(0x0A)
    return hashlib.sha256(bytes(manifest)).hexdigest()


def _format_raw(raw: int) -> str:
    negative = raw < 0
    magnitude = abs(raw)
    whole, frac = divmod(magnitude, 100_000_000)
    return ("-" if negative else "") + f"{whole}.{frac:08d}"


def read_lake_quotes_duckdb(lake_dir: str | Path) -> list[dict[str, Any]]:
    """可选只读查询：DuckDB 缺失时显式失败，不静默降级。"""
    try:
        import duckdb  # type: ignore
    except ImportError as exc:  # pragma: no cover - 环境相关
        raise RuntimeError(
            "读取 Parquet 数据湖需要 duckdb；请按 research/requirements.lock 安装，"
            "或改用实验档案的 quotes.jsonl"
        ) from exc

    root = Path(lake_dir).resolve()
    files = sorted(str(p) for p in root.rglob("*.parquet"))
    if not files:
        return []
    con = duckdb.connect(":memory:")
    try:
        con.execute("SET access_mode='READ_ONLY'")
        rows = con.execute(
            """
            SELECT ts, symbol, last, prev_close, open, high, low, volume_lots, turnover, quality
            FROM read_parquet(?)
            ORDER BY ts, symbol
            """,
            [files],
        ).fetchall()
    finally:
        con.close()
    return [
        {
            "ts": str(r[0]),
            "symbol": r[1],
            "last": _format_raw(int(r[2])),
            "prev_close": _format_raw(int(r[3])),
            "open": _format_raw(int(r[4])),
            "high": _format_raw(int(r[5])),
            "low": _format_raw(int(r[6])),
            "volume_lots": int(r[7]),
            "turnover": _format_raw(int(r[8])),
            "quality": int(r[9]),
        }
        for r in rows
    ]


def write_candidate_toml(path: str | Path, model: str, params: dict[str, str]) -> None:
    """写出供 qft-cli sandbox --candidate 直接加载的候选参数文件。"""
    lines = [f'model = "{model}"']
    for key in sorted(params):
        lines.append(f'{key} = "{params[key]}"')
    Path(path).write_text("\n".join(lines) + "\n", encoding="utf-8", newline="\n")
