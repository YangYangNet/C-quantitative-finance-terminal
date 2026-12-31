"""统计判据：单侧 t 检验（正态近似）、多重检验校正、Deflated Sharpe 与 Walk-forward 切分。"""

from __future__ import annotations

import math
from typing import Iterator, Sequence

EULER_GAMMA = 0.5772156649015329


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


def normal_cdf(x: float) -> float:
    return 0.5 * (1.0 + math.erf(x / math.sqrt(2.0)))


def normal_ppf(p: float) -> float:
    """标准正态分位数（Acklam 有理逼近，绝对误差约 1e-9）；p 必须在 (0, 1) 内。"""
    if not 0.0 < p < 1.0:
        if p <= 0.0:
            return -math.inf
        return math.inf
    a = (-3.969683028665376e01, 2.209460984245205e02, -2.759285104469687e02,
         1.383577518672690e02, -3.066479806614716e01, 2.506628277459239e00)
    b = (-5.447609879822406e01, 1.615858368580409e02, -1.556989798598866e02,
         6.680131188771972e01, -1.328068155288572e01)
    c = (-7.784894002430293e-03, -3.223964580411365e-01, -2.400758277161838e00,
         -2.549732539343734e00, 4.374664141464968e00, 2.938163982698783e00)
    d = (7.784695709041462e-03, 3.224671290700398e-01, 2.445134137142996e00,
         3.754408661907416e00)
    p_low = 0.02425
    p_high = 1.0 - p_low
    if p < p_low:
        q = math.sqrt(-2.0 * math.log(p))
        return (((((c[0] * q + c[1]) * q + c[2]) * q + c[3]) * q + c[4]) * q + c[5]) / (
            (((d[0] * q + d[1]) * q + d[2]) * q + d[3]) * q + 1.0
        )
    if p <= p_high:
        q = p - 0.5
        r = q * q
        return (((((a[0] * r + a[1]) * r + a[2]) * r + a[3]) * r + a[4]) * r + a[5]) * q / (
            ((((b[0] * r + b[1]) * r + b[2]) * r + b[3]) * r + b[4]) * r + 1.0
        )
    q = math.sqrt(-2.0 * math.log(1.0 - p))
    return -(((((c[0] * q + c[1]) * q + c[2]) * q + c[3]) * q + c[4]) * q + c[5]) / (
        (((d[0] * q + d[1]) * q + d[2]) * q + d[3]) * q + 1.0
    )


def probabilistic_sharpe_ratio(
    observed_sr: float, n_obs: int, skew: float = 0.0, kurtosis: float = 3.0
) -> float:
    """PSR：真实 Sharpe 大于 0 的概率（校正样本长度与收益偏度/峰度）。"""
    if n_obs < 2:
        return 0.0
    denom_sq = 1.0 - skew * observed_sr + (kurtosis - 1.0) / 4.0 * observed_sr * observed_sr
    if denom_sq <= 0.0:
        return 0.0
    z = observed_sr * math.sqrt(n_obs - 1.0) / math.sqrt(denom_sq)
    return normal_cdf(z)


def expected_max_sharpe(n_trials: int, trial_sr_std: float) -> float:
    """零技能假设下 N 次独立试验的最大 Sharpe 期望（极值理论近似）。"""
    if n_trials < 1 or trial_sr_std <= 0.0:
        return 0.0
    n = float(n_trials)
    if n_trials == 1:
        return 0.0
    first = (1.0 - EULER_GAMMA) * normal_ppf(1.0 - 1.0 / n)
    second = EULER_GAMMA * normal_ppf(1.0 - 1.0 / (n * math.e))
    return trial_sr_std * (first + second)


def deflated_sharpe_ratio(
    observed_sr: float,
    n_trials: int,
    trial_sr_std: float,
    n_obs: int,
    skew: float = 0.0,
    kurtosis: float = 3.0,
) -> float:
    """DSR（Bailey & López de Prado, 2014）：校正试验次数、样本长度与非正态后的真实 Sharpe>0 概率。

    observed_sr 为按观测频率计的 Sharpe（非年化）；n_trials 为尝试过的配置数（含被否决的）；
    trial_sr_std 为各次试验 Sharpe 的样本标准差；kurtosis 为非超额峰度（正态=3）。
    """
    if n_obs < 2 or n_trials < 1:
        return 0.0
    sr0 = expected_max_sharpe(n_trials, trial_sr_std)
    denom_sq = 1.0 - skew * observed_sr + (kurtosis - 1.0) / 4.0 * observed_sr * observed_sr
    if denom_sq <= 0.0:
        return 0.0
    z = (observed_sr - sr0) * math.sqrt(n_obs - 1.0) / math.sqrt(denom_sq)
    return normal_cdf(z)


def walk_forward_splits(
    n_samples: int, n_splits: int, embargo: int = 0
) -> Iterator[tuple[list[int], list[int]]]:
    """扩展窗 Walk-forward：按时间连续分块，训练集只含测试块之前的数据并剔除 embargo 个样本。"""
    if n_samples <= 0 or n_splits < 2 or n_splits > n_samples:
        return
    if embargo < 0:
        raise ValueError("embargo 必须为非负整数")
    fold = n_samples // n_splits
    remainder = n_samples % n_splits
    bounds: list[tuple[int, int]] = []
    start = 0
    for i in range(n_splits):
        size = fold + (1 if i < remainder else 0)
        bounds.append((start, start + size))
        start += size
    for test_start, test_end in bounds[1:]:
        train_end = max(0, test_start - embargo)
        if train_end <= 0:
            continue
        yield list(range(0, train_end)), list(range(test_start, test_end))
