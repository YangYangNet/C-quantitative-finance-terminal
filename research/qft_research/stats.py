"""统计判据：单侧 t 检验（正态近似）与多重检验校正。"""

from __future__ import annotations

import math
from typing import Sequence


def one_sample_t_pvalue(values: Sequence[float]) -> float:
    """H0: 均值 <= 0 vs H1: 均值 > 0；样本方差用 ddof=1，正态近似。"""
    n = len(values)
    if n < 2:
        return 1.0
    mean = sum(values) / n
    if mean <= 0:
        return 1.0
    var = sum((v - mean) ** 2 for v in values) / (n - 1)
    if var <= 0:
        return 1.0
    t_stat = mean / math.sqrt(var / n)
    cdf = 0.5 * (1.0 + math.erf(t_stat / math.sqrt(2.0)))
    return max(0.0, min(1.0, 1.0 - cdf))


def bonferroni(p_value: float, trials: int) -> float:
    if trials < 1:
        return 1.0
    return min(1.0, p_value * trials)
