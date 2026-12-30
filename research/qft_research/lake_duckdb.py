"""通过 DuckDB 只读查询数据湖 Parquet（可选依赖，ADR-039）。"""

from __future__ import annotations

from .lake import ReadOnlyLake, ResearchDependencyMissing

_BAR_COLUMNS = (
    "ts",
    "close_ts",
    "symbol",
    "open",
    "high",
    "low",
    "close",
    "settlement",
    "volume",
    "turnover",
    "open_interest",
    "bar_index",
)


def _sql_literal(text: str) -> str:
    return "'" + text.replace("'", "''") + "'"


def read_bars(
    lake: ReadOnlyLake,
    *,
    symbol: str | None = None,
    timeframe: str | None = None,
    exchange: str | None = None,
) -> list[dict[str, object]]:
    """以只读方式把数据湖 bar 读成字典列表；DuckDB 缺失时显式报错。"""
    try:
        import duckdb  # type: ignore[import-not-found]
    except ImportError as exc:
        raise ResearchDependencyMissing(
            "缺少 duckdb，请先安装 research/requirements.lock；"
            "黄金对拍链路不依赖此模块"
        ) from exc

    files = lake.parquet_files()
    if timeframe:
        files = [p for p in files if f"/{timeframe}/" in p.as_posix()]
    if exchange:
        files = [p for p in files if f"/{exchange}/" in p.as_posix()]
    if not files:
        return []

    paths = "[" + ",".join(_sql_literal(p.as_posix()) for p in files) + "]"
    sql = (
        "SELECT " + ", ".join(_BAR_COLUMNS)
        + " FROM read_parquet(" + paths + ", hive_partitioning=true) WHERE 1=1"
    )
    if symbol:
        sql += " AND symbol = " + _sql_literal(symbol)
    sql += " ORDER BY ts, symbol"

    connection = duckdb.connect(database=":memory:", read_only=True)
    try:
        result = connection.execute(sql)
        columns = [desc[0] for desc in result.description]
        return [dict(zip(columns, row)) for row in result.fetchall()]
    finally:
        connection.close()
