#!/usr/bin/env python3
"""检查 docs 内相对链接与锚点是否有效。

用法：python scripts/check_docs_links.py [--fix-report]
退出码 0 表示全部有效，1 表示存在失效链接。
"""
from __future__ import annotations

import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
LINK = re.compile(r"!?\[[^\]]*\]\(([^)\s]+)\)")
HEADING = re.compile(r"^#{1,6}\s+(.*?)\s*#*\s*$")
CJK = "\u4e00-\u9fff"


def slug(text: str) -> str:
    text = re.sub(r"\[([^\]]*)\]\([^)]*\)", r"\1", text)
    text = text.replace("`", "").replace("**", "").replace("__", "")
    text = text.replace("*", "").replace("~~", "")
    out = []
    for ch in text.lower():
        if ch.isalnum() or ch in "-_":
            out.append(ch)
        elif re.match(f"[{CJK}]", ch):
            out.append(ch)
        elif ch == " ":
            out.append("-")
    return "".join(out)


def anchors_of(path: Path) -> set[str]:
    found: set[str] = set()
    for line in path.read_text(encoding="utf-8").splitlines():
        m = HEADING.match(line)
        if m:
            found.add(slug(m.group(1)))
    return found


def main() -> int:
    problems: list[str] = []
    cache: dict[Path, set[str]] = {}
    for md in sorted(ROOT.rglob("*.md")):
        if any(part.startswith(".git") for part in md.parts):
            continue
        text = md.read_text(encoding="utf-8")
        for target in LINK.findall(text):
            if "://" in target or target.startswith(("mailto:", "#")):
                continue
            file_part, _, anchor = target.partition("#")
            dest = (md.parent / file_part).resolve() if file_part else md
            if not dest.exists():
                problems.append(f"{md.relative_to(ROOT)}: 文件不存在 -> {target}")
                continue
            if anchor and dest.suffix == ".md":
                if dest not in cache:
                    cache[dest] = anchors_of(dest)
                if anchor not in cache[dest]:
                    problems.append(
                        f"{md.relative_to(ROOT)}: 锚点不存在 -> {target}"
                    )
    if problems:
        print(f"发现 {len(problems)} 个问题：")
        for p in problems:
            print("  " + p)
        return 1
    print("所有相对链接与锚点有效。")
    return 0


if __name__ == "__main__":
    sys.exit(main())
