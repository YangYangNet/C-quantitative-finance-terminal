"""qfterm 离线研究层：只读数据湖 + 与 C++ 引擎对拍的参考实现。"""

from .lake import ReadOnlyLake, LakeFingerprintChanged, ResearchDependencyMissing

__all__ = ["ReadOnlyLake", "LakeFingerprintChanged", "ResearchDependencyMissing"]
