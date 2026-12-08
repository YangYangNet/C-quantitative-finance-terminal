#pragma once

#include <QStringList>

// --feed ctp 的独立入口；Binance 路径仍留在 main.cpp，互不污染。
[[nodiscard]] int run_ctp(const QStringList& args);

// main.cpp 的信号处理器只置原子量；CTP 路径轮询同一个标志。
[[nodiscard]] bool qft_live_stop_requested() noexcept;
