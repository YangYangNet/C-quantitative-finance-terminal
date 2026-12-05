#include <qft/market/bar_aggregator.hpp>
#include <qft/market/bar_writer.hpp>
#include <qft/market/binance.hpp>
#include <qft/market/bounded_queue.hpp>
#include <qft/market/snapshot_throttle.hpp>
#include <qft/market/tick_recorder.hpp>
#include <qft/storage/replay_feed.hpp>

#include <gtest/gtest.h>

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <iostream>
#include <string>

namespace {

TEST(Market, BinancePublicWebsocketUrlIsConfigurable) {
  qft::market::BinanceConfig config;
  EXPECT_EQ(qft::market::websocket_url(config),
            "wss://fstream.binance.com/public/ws/btcusdt@bookTicker");
  config.base_url = "wss://testnet.binance.vision/ws";
  config.streams = {"bookTicker", "aggTrade"};
  EXPECT_EQ(qft::market::websocket_url(config),
            "wss://testnet.binance.vision/stream?streams=btcusdt@bookTicker/btcusdt@aggTrade");
}

TEST(Market, StreamFullNameIsNormalizedBeforeAppendingSymbol) {
  qft::market::BinanceConfig config;
  config.streams = {"btcusdt@bookTicker"};
  EXPECT_EQ(qft::market::websocket_url(config),
            "wss://fstream.binance.com/public/ws/btcusdt@bookTicker");
  // 跨 symbol 流（以 ! 开头）不能误剥前缀。
  config.streams = {"!miniTicker@arr"};
  EXPECT_EQ(qft::market::websocket_url(config),
            "wss://fstream.binance.com/public/ws/btcusdt@!miniTicker@arr");
}

TEST(Market, BookTickerParsesToCausalUtcNsFixedPoint) {
  const std::string json =
      R"({"u":1,"s":"BTCUSDT","b":"93796.35000000","B":"0.01230000",)"
      R"("a":"93796.36000000","A":"0.04560000","E":1735689600123})";
  std::string error;
  const auto tick = qft::market::parse_book_ticker(json, &error);
  ASSERT_TRUE(tick.has_value()) << error;
  EXPECT_EQ(tick->symbol, "BTCUSDT");
  EXPECT_EQ(tick->ts, 1735689600123LL * 1'000'000LL);
  EXPECT_EQ(tick->bid_price_raw, 9'379'635'000'000LL);
  EXPECT_EQ(tick->ask_price_raw, 9'379'636'000'000LL);
  EXPECT_EQ(tick->bid_qty_raw, 1'230'000LL);
}

TEST(Market, KlineUsesExchangeOhlcvAndRightOpenCloseTime) {
  const std::string json =
      R"({"e":"kline","E":1735689600123,"s":"BTCUSDT","k":{)"
      R"("t":1735689540000,"T":1735689599999,"s":"BTCUSDT","i":"1m",)"
      R"("o":"93796.35000000","c":"93798.00000000","h":"93800.00000000",)"
      R"("l":"93795.00000000","v":"12.50000000","q":"1172460.00000000","x":true}})";
  std::string error;
  ASSERT_TRUE(qft::market::is_kline_event(json));
  EXPECT_FALSE(qft::market::is_kline_event(
      R"({"s":"BTCUSDT","b":"101","a":"102","E":1735689600123})"));
  const auto row = qft::market::parse_kline(json, &error);
  ASSERT_TRUE(row.has_value()) << error;
  EXPECT_EQ(row->symbol, "BTCUSDT");
  EXPECT_EQ(row->interval, "1m");
  EXPECT_EQ(row->ts, 1735689540000LL * 1'000'000LL);
  EXPECT_EQ(row->close_ts, row->ts + 60LL * 1'000'000'000LL);  // 右开区间，不是交易所 T
  EXPECT_EQ(row->event_ts, 1735689600123LL * 1'000'000LL);     // 延迟用 E
  EXPECT_EQ(row->open, 9'379'635'000'000LL);
  EXPECT_EQ(row->high, 9'380'000'000'000LL);
  EXPECT_EQ(row->low, 9'379'500'000'000LL);
  EXPECT_EQ(row->close, 9'379'800'000'000LL);
  EXPECT_EQ(row->volume, 1'250'000'000LL);  // 交易所成交量，不是挂单量之和
  EXPECT_EQ(row->turnover, 117'246'000'000'000LL);
  EXPECT_TRUE(row->closed);
}

TEST(Market, KlineWithZeroTradesKeepsVolumeZero) {
  const std::string json =
      R"({"e":"kline","E":1735689660123,"s":"BTCUSDT","k":{)"
      R"("t":1735689600000,"T":1735689659999,"s":"BTCUSDT","i":"1m",)"
      R"("o":"93798.00000000","c":"93798.00000000","h":"93798.00000000",)"
      R"("l":"93798.00000000","v":"0.00000000","q":"0.00000000","x":true}})";
  const auto row = qft::market::parse_kline(json);
  ASSERT_TRUE(row.has_value());
  EXPECT_EQ(row->volume, 0);
  EXPECT_EQ(row->turnover, 0);
  EXPECT_EQ(row->open, row->close);
}

TEST(Market, CrossedBookAndBrokenJsonAreRejected) {
  const std::string crossed =
      R"({"s":"BTCUSDT","b":"101","B":"1","a":"100","A":"1","E":1735689600123})";
  EXPECT_FALSE(qft::market::parse_book_ticker(crossed));
  EXPECT_FALSE(qft::market::parse_book_ticker(R"({"s":"BTCUSDT","E":1735689600123})"));
}

TEST(Market, BoundedQueueDropsInsteadOfBlocking) {
  qft::market::BoundedQueue<int> queue(2);
  EXPECT_TRUE(queue.try_push(1));
  EXPECT_TRUE(queue.try_push(2));
  EXPECT_FALSE(queue.try_push(3));
  EXPECT_EQ(queue.dropped(), 1U);
  EXPECT_EQ(queue.wait_pop().value(), 1);
  EXPECT_EQ(queue.wait_pop().value(), 2);
  queue.close();
  EXPECT_FALSE(queue.wait_pop().has_value());
}

TEST(Market, WaitPopForTimesOutThenDrainsAfterClose) {
  using Status = qft::market::BoundedQueue<int>::PopStatus;
  qft::market::BoundedQueue<int> queue(4);
  int value = -1;
  // 空队列短超时 -> Timeout，可用于触发定时 flush。
  EXPECT_EQ(queue.wait_pop_for(std::chrono::milliseconds(5), &value), Status::Timeout);
  EXPECT_TRUE(queue.try_push(7));
  EXPECT_TRUE(queue.try_push(8));
  // 有元素时立即返回 Value。
  EXPECT_EQ(queue.wait_pop_for(std::chrono::milliseconds(50), &value), Status::Value);
  EXPECT_EQ(value, 7);
  // close() 后先把剩余元素吐完，再 Closed —— 保证 Ctrl+C 收口不丢队列里的 tick。
  queue.close();
  EXPECT_EQ(queue.wait_pop_for(std::chrono::milliseconds(50), &value), Status::Value);
  EXPECT_EQ(value, 8);
  EXPECT_EQ(queue.wait_pop_for(std::chrono::milliseconds(50), &value), Status::Closed);
}

TEST(Market, SnapshotThrottleEnforces30HzAndMonotonicTimestamps) {
  qft::market::SnapshotThrottle throttle(30);
  const auto now_ns = [] {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
  };
  EXPECT_TRUE(throttle.observe({1'000'000LL, "BTCUSDT", 100, 101}));
  EXPECT_FALSE(throttle.observe({999'999LL, "BTCUSDT", 99, 100}));  // UI 不能闪回
  EXPECT_EQ(throttle.regressions(), 1U);
  EXPECT_TRUE(throttle.latest().ts == 1'000'000LL);
  const auto t0 = now_ns();
  EXPECT_TRUE(throttle.take(t0).has_value());
  EXPECT_FALSE(throttle.take(t0 + 10'000'000LL).has_value());  // 10ms < 33ms
  EXPECT_TRUE(throttle.take(t0 + 34'000'000LL).has_value());
}

TEST(Market, SnapshotThrottleTracksMonotonicityPerSource) {
  // 组合流交错：kline 的 E 是秒对齐、aggTrade 是逐笔毫秒，二者时间交错
  // 是正常现象，不能当成 timestamp_regressions。
  qft::market::SnapshotThrottle throttle(30);
  EXPECT_TRUE(throttle.observe({1'000'000LL, "BTCUSDT", 100, 101}, "kline"));
  EXPECT_TRUE(throttle.observe({999'000LL, "BTCUSDT", 99, 100}, "aggTrade"));
  EXPECT_EQ(throttle.regressions(), 0U);
  EXPECT_EQ(throttle.latest().ts, 1'000'000LL);  // UI 仍单调，不闪回

  // 同一事件源真的回退必须被拦下并计数。
  EXPECT_FALSE(throttle.observe({998'000LL, "BTCUSDT", 98, 99}, "aggTrade"));
  EXPECT_EQ(throttle.regressions(), 1U);
  EXPECT_TRUE(throttle.observe({1'001'000LL, "BTCUSDT", 101, 102}, "kline"));
  EXPECT_EQ(throttle.latest().ts, 1'001'000LL);

  // 断连清空后不应把旧源的"回退"算进新会话。
  throttle.clear();
  EXPECT_TRUE(throttle.observe({500'000LL, "BTCUSDT", 50, 51}, "aggTrade"));
  EXPECT_EQ(throttle.regressions(), 1U);  // 只保留上面那一次真实回退
}

TEST(Market, TicksRoundTripThroughParquetAndVerify) {
  const auto path = std::filesystem::temp_directory_path() / "qft_live_ticks.parquet";
  std::error_code ec;
  std::filesystem::remove(path, ec);
  qft::market::TickRecorder recorder(path, 2);
  for (std::size_t i = 0; i < 5; ++i) {
    qft::market::MarketTick tick;
    tick.ts = 1'736'889'600'000'000'000LL + static_cast<std::int64_t>(i) * 1'000'000LL;
    tick.symbol = "BTCUSDT";
    tick.bid_price_raw = 100 + static_cast<std::int64_t>(i);
    tick.ask_price_raw = 200 + static_cast<std::int64_t>(i);
    ASSERT_TRUE(recorder.append(tick));
  }
  ASSERT_TRUE(recorder.finish());
  EXPECT_EQ(recorder.written(), 5U);

  const auto report = qft::market::verify_ticks(path, "BTCUSDT");
  ASSERT_TRUE(report.has_value()) << report.error().message;
  EXPECT_EQ(report->rows, 5U);
  EXPECT_TRUE(report->ok());
  EXPECT_EQ(report->duplicate_violations, 0U);
  const auto wrong_symbol = qft::market::verify_ticks(path, "ETHUSDT");
  ASSERT_TRUE(wrong_symbol.has_value());
  EXPECT_FALSE(wrong_symbol->ok());
  // 保留样本供 `qft-cli verify --dataset ticks --file <path>` 冒烟验证。
  std::cout << "tick sample: " << path.string() << '\n';
}

TEST(Market, TickPartsShareFixedSchemaAcrossMagnitudeChanges) {
  const auto path = std::filesystem::temp_directory_path() / "qft_live_mixed.parquet";
  std::error_code ec;
  std::filesystem::remove(path, ec);
  qft::market::TickRecorder recorder(path, 2);  // 两次 append 一个分片
  const auto make_tick = [](std::int64_t i, std::int64_t qty) {
    qft::market::MarketTick tick;
    tick.ts = 1'736'889'600'000'000'000LL + i * 1'000'000LL;
    tick.symbol = "BTCUSDT";
    tick.bid_price_raw = 100 + i;
    tick.ask_price_raw = 200 + i;
    tick.bid_qty_raw = qty;
    tick.ask_qty_raw = qty;
    return tick;
  };
  // 第一批 qty 可用 INTEGER 表示，第二批超过 INT32_MAX；schema 必须一致。
  ASSERT_TRUE(recorder.append(make_tick(0, 1'000'000)));
  ASSERT_TRUE(recorder.append(make_tick(1, 1'000'000)));
  ASSERT_TRUE(recorder.append(make_tick(2, 3'000'000'000LL)));
  ASSERT_TRUE(recorder.append(make_tick(3, 3'000'000'000LL)));
  ASSERT_TRUE(recorder.finish());
  const auto report = qft::market::verify_ticks(path, "BTCUSDT");
  ASSERT_TRUE(report.has_value()) << report.error().message;
  EXPECT_EQ(report->rows, 4U);
  EXPECT_TRUE(report->ok());
  std::filesystem::remove(path, ec);
}

TEST(Market, MergePartsProducesSingleVerifiableFile) {
  const auto stem = std::filesystem::temp_directory_path() / "qft_live_merge";
  const auto merged = stem.string() + ".merged.parquet";
  std::error_code ec;
  std::filesystem::remove_all(stem, ec);
  std::filesystem::remove(merged, ec);
  {
    qft::market::TickRecorder recorder(stem.string(), 2);
    for (std::int64_t i = 0; i < 4; ++i) {
      qft::market::MarketTick tick;
      tick.ts = 1'736'889'600'000'000'000LL + i * 1'000'000LL;
      tick.symbol = "BTCUSDT";
      tick.bid_price_raw = 100 + i;
      tick.ask_price_raw = 200 + i;
      tick.bid_qty_raw = 1;
      tick.ask_qty_raw = 1;
      ASSERT_TRUE(recorder.append(tick));
    }
    // 不调 finish()，模拟被中断；用 merge 把分片收口。
  }
  const auto parts = stem.string() + "_parts/*.parquet";
  ASSERT_TRUE(qft::market::merge_tick_parts(parts, merged));
  const auto report = qft::market::verify_ticks(merged, "BTCUSDT");
  ASSERT_TRUE(report.has_value()) << report.error().message;
  EXPECT_EQ(report->rows, 4U);
  EXPECT_TRUE(report->ok());
  std::filesystem::remove_all(stem, ec);
  std::filesystem::remove(merged, ec);
}

TEST(Market, VerifyAcceptsPartGlobAfterInterruptedRecording) {
  const auto stem = std::filesystem::temp_directory_path() / "qft_live_glob";
  const auto parts = stem.string() + "_parts";
  std::error_code ec;
  std::filesystem::remove_all(stem, ec);
  std::filesystem::remove_all(parts, ec);
  // 不调 finish()，模拟进程在 30 分钟录制中被杀、只剩分片的情形。
  {
    qft::market::TickRecorder recorder(stem.string(), 1);
    for (std::int64_t i = 0; i < 4; ++i) {
      qft::market::MarketTick tick;
      tick.ts = 1'736'889'600'000'000'000LL + i * 1'000'000LL;
      tick.symbol = "BTCUSDT";
      tick.bid_price_raw = 100 + i;
      tick.ask_price_raw = 200 + i;
      tick.bid_qty_raw = 1;
      tick.ask_qty_raw = 1;
      ASSERT_TRUE(recorder.append(tick));
    }
  }
  const auto report = qft::market::verify_ticks(parts + "/*.parquet", "BTCUSDT");
  ASSERT_TRUE(report.has_value()) << report.error().message;
  EXPECT_EQ(report->rows, 4U);
  EXPECT_TRUE(report->ok());
  std::filesystem::remove_all(stem, ec);
  std::filesystem::remove_all(parts, ec);
}

qft::market::MarketTick make_tick(std::int64_t ts, std::int64_t bid, std::int64_t ask,
                                  std::int64_t qty = 1) {
  qft::market::MarketTick tick;
  tick.ts = ts;
  tick.symbol = "BTCUSDT";
  tick.bid_price_raw = bid;
  tick.ask_price_raw = ask;
  tick.bid_qty_raw = qty;
  tick.ask_qty_raw = qty;
  return tick;
}

TEST(Market, BarAggregatorBucketsByOpenTimeAndKeepsCausalClose) {
  qft::market::BarAggregator agg(std::chrono::minutes{1});
  const std::int64_t base = 1'736'889'600'000'000'000LL;  // 整分钟
  // 第一分钟：3 笔，价格 100/104/102（中点），volume 累加 2*(1+2+3)=12
  EXPECT_FALSE(agg.feed(make_tick(base, 99, 101, 1)).has_value());
  EXPECT_FALSE(agg.feed(make_tick(base + 10'000'000'000LL, 103, 105, 2)).has_value());
  EXPECT_FALSE(agg.feed(make_tick(base + 20'000'000'000LL, 101, 103, 3)).has_value());
  // 第二分钟第一笔挤出第一根
  auto bar = agg.feed(make_tick(base + 60'000'000'000LL, 199, 201, 1));
  ASSERT_TRUE(bar.has_value());
  EXPECT_EQ(bar->ts, base);
  EXPECT_EQ(bar->close_ts, base + 20'000'000'000LL);
  EXPECT_EQ(bar->open, 100);
  EXPECT_EQ(bar->high, 104);
  EXPECT_EQ(bar->low, 100);
  EXPECT_EQ(bar->close, 102);
  EXPECT_EQ(bar->volume, 12);
  // finish() 吐末根（不足一分钟也落盘）
  auto last = agg.finish();
  ASSERT_TRUE(last.has_value());
  EXPECT_EQ(last->ts, base + 60'000'000'000LL);
  EXPECT_EQ(last->close, 200);
  EXPECT_FALSE(agg.finish().has_value());
}

TEST(Market, CurrentBarReflectsFormingBucketWithoutConsumingIt) {
  qft::market::BarAggregator agg(std::chrono::minutes{1});
  const std::int64_t base = 1'736'889'600'000'000'000LL;
  EXPECT_FALSE(agg.current().has_value());

  ASSERT_FALSE(agg.feed(make_tick(base, 99, 101, 1)).has_value());
  auto forming = agg.current();
  ASSERT_TRUE(forming.has_value()) << "未闭合的桶也必须能被实时 UI 读到";
  EXPECT_EQ(forming->ts, base);
  EXPECT_EQ(forming->close, 100);
  EXPECT_EQ(forming->volume, 2);

  ASSERT_FALSE(agg.feed(make_tick(base + 10'000'000'000LL, 103, 105, 2)).has_value());
  forming = agg.current();
  ASSERT_TRUE(forming.has_value());
  EXPECT_EQ(forming->open, 100);  // current() 是副本，改动不得回头污染 open
  EXPECT_EQ(forming->high, 104);
  EXPECT_EQ(forming->close, 104);
  EXPECT_EQ(forming->volume, 6);  // 2*(1+2)，bid_qty + ask_qty 逐笔累加

  // heavy tick 闭合上一根之后，current() 指向新桶，而非已被吐出的那根。
  auto closed = agg.feed(make_tick(base + 60'000'000'000LL, 199, 201, 1));
  ASSERT_TRUE(closed.has_value());
  EXPECT_EQ(closed->close, 104);
  auto next = agg.current();
  ASSERT_TRUE(next.has_value());
  EXPECT_EQ(next->ts, base + 60'000'000'000LL);
  EXPECT_EQ(next->close, 200);
}

TEST(Market, BarAggregatorUsesTradingDayForNightSession) {
  qft::market::BarAggregator agg(std::chrono::minutes{1});
  // UTC 13:20 = 北京时间 21:20，cutover(21:00) 后归属下一交易日 2025-01-15。
  const std::int64_t ts = 1'736'860'800'000'000'000LL;  // 2025-01-14T13:20:00Z
  EXPECT_EQ(agg.trading_day(ts).to_string(), "2025-01-15");
  // 同一天 UTC 12:40（北京 20:40）仍属 01-14。
  EXPECT_EQ(agg.trading_day(ts - 40 * 60'000'000'000LL).to_string(), "2025-01-14");
}

TEST(Market, LiveBarsRoundTripThroughDataLakeIsIdenticalToReplaySchema) {
  const auto root = std::filesystem::temp_directory_path() / "qft_live_bars_lake";
  const auto staging = std::filesystem::temp_directory_path() / "qft_live_bars_stage.parquet";
  std::error_code ec;
  std::filesystem::remove_all(root, ec);
  std::filesystem::remove(staging, ec);

  // 这里只验证 schema 同构；bar 字段直接按交易所 kline 口径构造，
  // 不再用 bookTicker 的中点价/挂单量（那不是成交量，不得写 bars）。
  const std::int64_t base = 1'736'889'600'000'000'000LL;
  std::vector<qft::storage::BarRow> bars;
  for (int i = 0; i < 4; ++i) {
    qft::storage::BarRow bar;
    bar.ts = base + i * 60LL * 1'000'000'000LL;
    bar.close_ts = bar.ts + 60LL * 1'000'000'000LL;
    bar.symbol = "BTCUSDT";
    bar.open = 100 + i;
    bar.high = 110 + i;
    bar.low = 95 + i;
    bar.close = 105 + i;
    bar.volume = 100 + i;
    bars.push_back(bar);
  }
  ASSERT_EQ(bars.size(), 4U);

  qft::market::LiveBarWriteOptions options;
  options.data_root = root;
  options.staging_parquet = staging;
  options.exchange = "BINANCE";
  auto written = qft::market::write_live_bars(bars, options);
  ASSERT_TRUE(written.has_value()) << written.error().message;
  EXPECT_EQ(written->rows, bars.size());

  // 与回测读同一条 ReplayFeed 路径，验证 schema 完全同构。
  qft::storage::ReplayFeed feed;
  qft::storage::ReplayOptions ro;
  ro.data_root = root;
  ro.timeframe = "1m";
  ro.exchange = "BINANCE";
  ro.symbol = "BTCUSDT";
  ASSERT_TRUE(feed.open(ro));
  ASSERT_EQ(feed.size(), bars.size());
  qft::storage::BarRow first;
  ASSERT_TRUE(feed.next(first));
  EXPECT_EQ(first.ts, bars.front().ts);
  EXPECT_EQ(first.open, bars.front().open);
  EXPECT_EQ(first.high, bars.front().high);
  EXPECT_EQ(first.low, bars.front().low);
  EXPECT_EQ(first.close, bars.front().close);
  EXPECT_EQ(first.volume, bars.front().volume);
  feed.close();
  std::filesystem::remove_all(root, ec);
}

TEST(Market, CompactLiveBarsMergesSameDayPartsIntoOneFile) {
  const auto root = std::filesystem::temp_directory_path() / "qft_compact_lake";
  const auto staging = std::filesystem::temp_directory_path() / "qft_compact_stage.parquet";
  std::error_code ec;
  std::filesystem::remove_all(root, ec);
  std::filesystem::remove(staging, ec);

  const auto make_bar = [](int minute) {
    qft::storage::BarRow bar;
    bar.ts = 1'735'689'600'000'000'000LL + minute * 60LL * 1'000'000'000LL;
    bar.close_ts = bar.ts + 60LL * 1'000'000'000LL;
    bar.symbol = "BTCUSDT";
    bar.open = bar.high = bar.low = bar.close = 100 + minute;
    bar.volume = 10 + minute;
    return bar;
  };
  qft::market::LiveBarWriteOptions options;
  options.data_root = root;
  options.staging_parquet = staging;
  options.exchange = "BINANCE";
  ASSERT_TRUE(qft::market::write_live_bars({make_bar(0), make_bar(1)}, options));
  ASSERT_TRUE(qft::market::write_live_bars({make_bar(2), make_bar(3)}, options));

  const auto year_dir = root / "bars" / "tf=1m" / "exchange=BINANCE" / "year=2025";
  const auto count_parts = [&] {
    std::size_t n = 0;
    for (std::filesystem::directory_iterator it(year_dir, ec), end; !ec && it != end;
         it.increment(ec)) {
      if (it->path().extension() == ".parquet") ++n;
    }
    return n;
  };
  ASSERT_EQ(count_parts(), 2U);

  const auto compacted = qft::market::compact_live_bars(root, "1m", "BINANCE");
  ASSERT_TRUE(compacted.has_value()) << compacted.error().message;
  EXPECT_EQ(compacted->input_files, 2U);
  EXPECT_EQ(compacted->output_files, 1U);
  EXPECT_EQ(count_parts(), 1U);

  qft::storage::ReplayFeed feed;
  qft::storage::ReplayOptions ro;
  ro.data_root = root;
  ro.timeframe = "1m";
  ro.exchange = "BINANCE";
  ASSERT_TRUE(feed.open(ro));
  EXPECT_EQ(feed.size(), 4U);
  feed.close();

  // 幂等：再次 compact 不应重复计数，也不应重写文件。
  const auto again = qft::market::compact_live_bars(root, "1m", "BINANCE");
  ASSERT_TRUE(again.has_value()) << again.error().message;
  EXPECT_EQ(again->input_files, 0U);
  EXPECT_EQ(again->output_files, 0U);
  EXPECT_EQ(count_parts(), 1U);

  // 人为制造"已合并文件 + 重复分片"：旧实现会把重复行写进去。
  std::filesystem::copy(year_dir / "part-2025-01-01.parquet", year_dir / "part-000003.parquet", ec);
  ASSERT_FALSE(ec);
  const auto dedup = qft::market::compact_live_bars(root, "1m", "BINANCE");
  ASSERT_TRUE(dedup.has_value()) << dedup.error().message;
  ASSERT_TRUE(feed.open(ro));
  EXPECT_EQ(feed.size(), 4U);  // (symbol, ts) 去重后仍是 4 根
  EXPECT_EQ(dedup->rows, 4U);
  feed.close();

  // 同一天追加新分片后再次 compact：旧合并文件里的 4 根不能丢。
  ASSERT_TRUE(qft::market::write_live_bars({make_bar(4)}, options));
  const auto append = qft::market::compact_live_bars(root, "1m", "BINANCE");
  ASSERT_TRUE(append.has_value()) << append.error().message;
  ASSERT_TRUE(feed.open(ro));
  EXPECT_EQ(feed.size(), 5U);
  feed.close();
  EXPECT_EQ(count_parts(), 1U);

  std::filesystem::remove_all(root, ec);
}

}  // namespace
