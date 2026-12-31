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


def _decimal8(text: Any) -> str:
    from .reference import fmt_fixed, parse_fixed

    return fmt_fixed(parse_fixed(str(text)), 8)


def _canonical_quotes(quotes: list[dict[str, Any]]) -> str:
    lines: list[str] = []
    for q in quotes:
        try:
            lines.append(
                "|".join(
                    [
                        str(q["ts"]),
                        str(q["symbol"]),
                        _decimal8(q["last"]),
                        _decimal8(q["prev_close"]),
                        _decimal8(q["open"]),
                        _decimal8(q["high"]),
                        _decimal8(q["low"]),
                        str(int(q["volume_lots"])),
                        _decimal8(q["turnover"]),
                        str(int(q["quality"])),
                    ]
                )
                + "\n"
            )
        except (KeyError, ValueError, TypeError) as exc:
            raise ArchiveError(f"quotes.jsonl 字段缺失或不合法: {exc}") from exc
    return "".join(lines)


def _canonical_run(
    decisions: list[dict[str, Any]],
    fills: list[dict[str, Any]],
    samples: list[dict[str, Any]],
    rejections: list[dict[str, Any]],
) -> str:
    from .reference import parse_fixed

    digest: list[str] = []
    for d in decisions:
        for key in ("decision_id", "ts", "symbol", "action", "qty", "reason", "model_version"):
            if key not in d:
                raise ArchiveError(f"决策记录缺少字段: {key}")
        digest.append(
            f"D|{d['decision_id']}|{d['ts']}|{d['symbol']}|{d['action']}|{d['qty']}|"
            f"{d['reason']}|{d['model_version']}\n"
        )
    for f in fills:
        for key in (
            "decision_id", "decision_ts", "ts", "symbol", "action", "qty",
            "price", "fee", "realized_pnl",
        ):
            if key not in f:
                raise ArchiveError(f"成交记录缺少字段: {key}")
        digest.append(
            f"F|{f['decision_id']}|{f['decision_ts']}|{f['ts']}|{f['symbol']}|{f['action']}|"
            f"{f['qty']}|{parse_fixed(str(f['price']))}|{parse_fixed(str(f['fee']))}|"
            f"{parse_fixed(str(f['realized_pnl']))}\n"
        )
    for s in samples:
        for key in (
            "sample_id", "decision_id", "ts", "symbol", "fill_price", "qty", "reason",
            "assumptions", "realized_pnl",
        ):
            if key not in s:
                raise ArchiveError(f"样本记录缺少字段: {key}")
        assumptions = s["assumptions"]
        for key in ("slippage_bps", "fee_bps"):
            if key not in assumptions:
                raise ArchiveError(f"样本成交假设缺少字段: {key}")
        digest.append(
            f"S|{s['sample_id']}|{s['decision_id']}|{s['ts']}|{s['symbol']}|"
            f"{parse_fixed(str(s['fill_price']))}|{s['qty']}|{s['reason']}|"
            f"{parse_fixed(str(s['realized_pnl']))}|{assumptions['slippage_bps']}|"
            f"{assumptions['fee_bps']}\n"
        )
    for r in rejections:
        for key in ("decision_id", "reason"):
            if key not in r:
                raise ArchiveError(f"拒绝记录缺少字段: {key}")
        digest.append(f"R|{r['decision_id']}|{r['reason']}\n")
    return "".join(digest)


def validate_experiment(experiment_dir: str | Path) -> dict[str, Any]:
    """MD-06 完整性校验：字段缺失或指纹不符时显式报错，不静默继续。"""
    exp = Path(experiment_dir)
    meta = load_experiment(exp)
    quotes = load_jsonl(exp / "quotes.jsonl")
    decisions = load_jsonl(exp / "decisions.jsonl")
    fills = load_jsonl(exp / "fills.jsonl")
    samples = load_jsonl(exp / "samples.jsonl")
    rejections = load_jsonl(exp / "rejections.jsonl")

    data_fp = hashlib.sha256(_canonical_quotes(quotes).encode("utf-8")).hexdigest()
    if data_fp != meta["data_fingerprint"]:
        raise ArchiveError(
            f"数据指纹不符: 记录={meta['data_fingerprint']} 重算={data_fp}"
        )
    run_fp = hashlib.sha256(
        _canonical_run(decisions, fills, samples, rejections).encode("utf-8")
    ).hexdigest()
    if run_fp != meta["run_fingerprint"]:
        raise ArchiveError(f"运行指纹不符: 记录={meta['run_fingerprint']} 重算={run_fp}")

    exit_fills = [f for f in fills if f["action"] in ("SELL", "EXIT")]
    sample_ids = [s["decision_id"] for s in samples]
    if sorted(sample_ids) != sorted(f["decision_id"] for f in exit_fills):
        raise ArchiveError("每笔 SELL/EXIT 成交必须且只能对应一条训练样本")

    return meta


def load_experiment_bundle(experiment_dir: str | Path) -> dict[str, Any]:
    """一次性只读消费整轮实验档案（供优化/评估流程使用，传入前先做完整性校验）。"""
    exp = Path(experiment_dir)
    validate_experiment(exp)
    return {
        "meta": load_experiment(exp),
        "quotes": load_jsonl(exp / "quotes.jsonl"),
        "decisions": load_jsonl(exp / "decisions.jsonl"),
        "fills": load_jsonl(exp / "fills.jsonl"),
        "samples": load_jsonl(exp / "samples.jsonl"),
        "rejections": load_jsonl(exp / "rejections.jsonl"),
        "trades_csv": (exp / "trades.csv").read_text(encoding="utf-8"),
        "metrics": json.loads((exp / "metrics.json").read_text(encoding="utf-8")),
    }
