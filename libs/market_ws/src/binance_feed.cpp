#include <qft/market/binance_feed.hpp>

#include <qft/core/result.hpp>

#include <QAbstractSocket>
#include <QByteArray>
#include <QCoreApplication>
#include <QMetaObject>
#include <QRandomGenerator>
#include <QSslSocket>
#include <QThread>
#include <QTimer>
#include <QUrl>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <iomanip>
#include <iostream>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

namespace qft::market {
namespace {

// 5s 无有效 tick 即认为流名/订阅有问题（正常 bookTicker 远高于此频率）。
constexpr std::int64_t kStaleThresholdNs = 5'000'000'000LL;
// TCP 还活着但数据流静默时，socketError/disconnected 都不会来；持续 Stale
// 到 20s 必须主动掐断连接，否则会像 30 分钟长稳那样静默停摆十几分钟。
constexpr std::int64_t kStaleReconnectNs = 20'000'000'000LL;

std::int64_t steady_ns() noexcept {
  return std::chrono::duration_cast<std::chrono::nanoseconds>(
             std::chrono::steady_clock::now().time_since_epoch())
      .count();
}

// RFC6455 要求 Sec-WebSocket-Key 为 16 字节随机数据的 base64；QUuid 的字节
// 布局不是按这个用途设计的，Binance 不校验不代表别的服务器也不校验。
QByteArray random_bytes(qsizetype size) {
  QByteArray bytes(size, Qt::Uninitialized);
  for (qsizetype i = 0; i < size; i += 4) {
    const auto value = QRandomGenerator::global()->generate();
    for (qsizetype j = 0; j < 4 && i + j < size; ++j) {
      bytes[i + j] = static_cast<char>((value >> (j * 8)) & 0xFF);
    }
  }
  return bytes;
}

struct SharedStats {
  std::atomic<std::uint64_t> msgs_total{0};
  std::atomic<std::uint64_t> decode_errors{0};
  // 排定重试次数：由 schedule_reconnect() 递增，含连接从未成功的失败路径。
  // 它不等于"成功重连次数"，UI/日志不要混用这两个语义。
  std::atomic<std::uint64_t> reconnect_count{0};
  std::atomic<std::uint64_t> dropped_ticks{0};
  std::atomic<std::uint64_t> timestamp_regressions{0};
  std::atomic<std::uint64_t> snapshots{0};
  std::atomic<std::uint64_t> timer_ticks{0};
  std::atomic<std::int64_t> last_msg_ts{0};
};

// 组合流（/stream?streams=...）的消息外层是 {"stream":...,"data":{...}}。
std::string_view unwrap_combined(std::string_view json) {
  const auto pos = json.find("\"data\":{");
  if (pos == std::string_view::npos) return json;
  return json.substr(pos + 7);
}

// Qt 安装里没有 QtWebSockets 模块，但 Qt Network 自带 QSslSocket。这里实现
// RFC6455 的最小客户端：握手（wss 用 TLS，ws 用明文）+ 文本帧解析（含分片/ping）。
class WsClient : public QObject {
  Q_OBJECT
 public:
  explicit WsClient(QUrl url, QObject* parent = nullptr) : QObject(parent), url_(std::move(url)) {
    socket_ = new QSslSocket(this);
    connect(socket_, &QSslSocket::connected, this, &WsClient::on_socket_connected);
    connect(socket_, &QSslSocket::disconnected, this, &WsClient::on_socket_disconnected);
    connect(socket_, &QSslSocket::readyRead, this, &WsClient::on_ready_read);
    connect(socket_, &QSslSocket::errorOccurred, this,
            [this](QAbstractSocket::SocketError) { emit socketError(); });
    connect(this, &WsClient::socketError, this, [this] { socket_->abort(); });
  }

  void open() {
    buffer_.clear();
    handshake_done_ = false;
    fragment_.clear();
    const auto host = url_.host();
    const auto port = static_cast<std::uint16_t>(url_.port(443));
    if (url_.scheme().compare(QStringLiteral("wss"), Qt::CaseInsensitive) == 0) {
      socket_->connectToHostEncrypted(host, port);
    } else {
      socket_->connectToHost(host, port);
    }
  }

  void close() {
    if (socket_->state() != QAbstractSocket::UnconnectedState) socket_->disconnectFromHost();
  }

  // 静默流需要立刻断链，等待优雅 close 可能永远收不到对端 FIN。
  void abort() { socket_->abort(); }

 signals:
  void connected();
  void disconnected();
  void socketError();
  void textReceived(const QString& text);

 private slots:
  void on_socket_connected() {
    const auto key = random_bytes(16).toBase64();
    const auto target = url_.path().isEmpty() ? QStringLiteral("/") : url_.path();
    const auto request = QStringLiteral("GET %1%2 HTTP/1.1\r\n"
                                        "Host: %3\r\n"
                                        "Upgrade: websocket\r\n"
                                        "Connection: Upgrade\r\n"
                                        "Sec-WebSocket-Key: %4\r\n"
                                        "Sec-WebSocket-Version: 13\r\n"
                                        "User-Agent: qft-live\r\n\r\n")
                             .arg(target,
                                  url_.hasQuery() ? QStringLiteral("?") + url_.query() : QString(),
                                  url_.host(), QString::fromLatin1(key));
    socket_->write(request.toLatin1());
    socket_->flush();
  }

  void on_socket_disconnected() { emit disconnected(); }

  void on_ready_read() {
    buffer_.append(socket_->readAll());
    if (!handshake_done_) {
      const auto end = buffer_.indexOf("\r\n\r\n");
      if (end < 0) return;
      const auto header = buffer_.left(static_cast<qsizetype>(end));
      handshake_done_ = header.contains("101");
      buffer_.remove(0, static_cast<qsizetype>(end) + 4);
      if (!handshake_done_) {
        // 不调用 close()：abort 立即中断，避免与 disconnected 信号竞争。
        emit socketError();
        return;
      }
      emit connected();
    }
    parse_frames();
  }

 private:
  void send_frame(char opcode, const QByteArray& payload) {
    QByteArray frame;
    frame.append(static_cast<char>(0x80 | opcode));
    const auto mask = random_bytes(4);
    const auto size = payload.size();
    if (size < 126) {
      frame.append(static_cast<char>(0x80 | size));
    } else if (size <= 0xFFFF) {
      frame.append(static_cast<char>(0x80 | 126));
      frame.append(static_cast<char>((size >> 8) & 0xFF));
      frame.append(static_cast<char>(size & 0xFF));
    } else {
      frame.append(static_cast<char>(0x80 | 127));
      for (int i = 7; i >= 0; --i) frame.append(static_cast<char>((size >> (i * 8)) & 0xFF));
    }
    frame.append(mask);
    for (qsizetype i = 0; i < size; ++i) {
      frame.append(static_cast<char>(payload[i] ^ mask[i % 4]));
    }
    socket_->write(frame);
    socket_->flush();
  }

  void parse_frames() {
    while (buffer_.size() >= 2) {
      const auto b0 = static_cast<unsigned char>(buffer_[0]);
      const auto b1 = static_cast<unsigned char>(buffer_[1]);
      const bool fin = (b0 & 0x80) != 0;
      const int opcode = b0 & 0x0F;
      const bool masked = (b1 & 0x80) != 0;
      std::uint64_t length = b1 & 0x7F;
      qsizetype cursor = 2;
      if (length == 126) {
        if (buffer_.size() < cursor + 2) return;
        length = (static_cast<unsigned char>(buffer_[cursor]) << 8) |
                 static_cast<unsigned char>(buffer_[cursor + 1]);
        cursor += 2;
      } else if (length == 127) {
        if (buffer_.size() < cursor + 8) return;
        for (int i = 0; i < 8; ++i) {
          length = (length << 8) | static_cast<unsigned char>(buffer_[cursor + i]);
        }
        cursor += 8;
      }
      if (masked) cursor += 4;
      if (static_cast<std::uint64_t>(buffer_.size() - cursor) < length) return;
      QByteArray payload =
          buffer_.mid(static_cast<qsizetype>(cursor), static_cast<qsizetype>(length));
      if (masked) {
        const auto mask_offset = cursor - 4;
        for (qsizetype i = 0; i < payload.size(); ++i) {
          payload[i] = static_cast<char>(
              payload[i] ^ buffer_[static_cast<qsizetype>(mask_offset) + (i % 4)]);
        }
      }
      buffer_.remove(0, cursor + static_cast<qsizetype>(length));

      if (opcode == 0x8) {
        close();
        emit disconnected();
        return;
      }
      if (opcode == 0x9) {
        send_frame(0xA, payload);  // ping -> pong
        continue;
      }
      if (opcode == 0xA) continue;
      if (opcode == 0x1 || opcode == 0x0) {
        fragment_.append(payload);
        if (fin) {
          emit textReceived(QString::fromUtf8(fragment_));
          fragment_.clear();
        }
      }
    }
  }

  QUrl url_;
  QSslSocket* socket_ = nullptr;
  QByteArray buffer_;
  QByteArray fragment_;
  bool handshake_done_ = false;
};

class Worker : public QObject {
  Q_OBJECT
 public:
  Worker(QUrl url, std::vector<std::string> streams, BoundedQueue<MarketTick>* queue,
         SnapshotThrottle* throttle, MarketDataSink* sink, SharedStats* stats,
         std::atomic<FeedState>* state)
      : url_(std::move(url)),
        streams_(std::move(streams)),
        queue_(queue),
        throttle_(throttle),
        sink_(sink),
        stats_(stats),
        state_(state),
        reconnect_timer_(this),
        snapshot_timer_(this) {
    reconnect_timer_.setSingleShot(true);
    snapshot_timer_.setTimerType(Qt::PreciseTimer);  // 30Hz 不能被 Coarse 定时器拖到 ~20Hz
    snapshot_timer_.setInterval(1000 / 30);
  }

 public slots:
  void open() {
    stopping_ = false;
    if (debug_enabled_) {
      std::cerr << "[DEBUG] websocket_url=" << url_.toString(QUrl::RemoveUserInfo).toStdString()
                << "\n[DEBUG] config.streams=[";
      for (std::size_t i = 0; i < streams_.size(); ++i) {
        if (i) std::cerr << ", ";
        std::cerr << streams_[i];
      }
      std::cerr << "]\n";
    }
    if (!client_) {
      client_ = new WsClient(url_, this);
      connect(client_, &WsClient::connected, this, &Worker::on_connected);
      connect(client_, &WsClient::disconnected, this, &Worker::on_disconnected);
      connect(client_, &WsClient::socketError, this, &Worker::on_socket_error);
      connect(client_, &WsClient::textReceived, this, &Worker::on_message);
      connect(&reconnect_timer_, &QTimer::timeout, this, &Worker::do_open);
      connect(&snapshot_timer_, &QTimer::timeout, this, &Worker::on_snapshot_tick);
    }
    do_open();
    snapshot_timer_.start();
  }

  void do_open() {
    if (stopping_) return;
    set_state(FeedState::Connecting);
    client_->open();
  }

  void shutdown() {
    stopping_ = true;
    snapshot_timer_.stop();
    reconnect_timer_.stop();
    if (client_) client_->close();
  }

 private slots:
  void on_connected() {
    backoff_ms_ = 1000;  // 成功连接后立即复位指数退避
    last_activity_ns_ = steady_ns();
    stale_reported_ = false;
    set_state(FeedState::Subscribed);
  }

  void on_disconnected() {
    if (stopping_) return;
    drop_snapshot();
    set_state(FeedState::Disconnected);
    schedule_reconnect();
  }

  // 连接被拒 / DNS 失败 / TLS 失败 / 非 101 响应时，socket 从未进入 Connected，
  // 不会发 disconnected —— 必须在这里也排重连，否则"杀网 30s"场景永久停摆。
  void on_socket_error() {
    if (stopping_) return;
    drop_snapshot();
    set_state(FeedState::Failed);
    schedule_reconnect();
  }

  void on_message(const QString& text) {
    // string_view 必须指向活着的字符串：toStdString() 的临时对象会在本表达式
    // 结束时析构，直接返回 view 会读到已释放内存（调试版显示为 0xdd 填充）。
    const std::string raw = text.toStdString();
    const auto json = unwrap_combined(raw);
    // 诊断：组合流外层 {"stream":"btcusdt@kline_1m","data":{...}} 必须用未解包的
    // raw 取 stream 名（unwrap_combined 会丢掉它），事件类型 e 在内层 json。
    // 只在 QFT_LIVE_DEBUG=1 时统计，每 100 条打印一次分布，确认"到底订到了哪几路"。
    if (debug_enabled_) {
      const auto outer = json_field(raw, "stream");
      const auto event = json_field(json, "e");
      const std::string key = std::string(outer ? *outer : "<none>") + " | e=" +
                              (event ? std::string(*event) : "<none>");
      ++stream_event_counts_[key];
      if (++debug_msg_count_ % 100 == 0) {
        std::cerr << "[DEBUG] 收到 " << debug_msg_count_ << " 条，stream/e 分布：\n";
        for (const auto& [name, count] : stream_event_counts_) {
          std::cerr << "[DEBUG]   " << name << " x" << count << '\n';
        }
      }
    }
    std::string error;
    // 组合流里可能同时有 bookTicker 与 kline：按事件类型分派，不能把 kline
    // 当 bookTicker 解析（否则全部进 decode_errors，且永远写不出正确 bar）。
    const bool is_kline = is_kline_event(json);
    const bool is_agg_trade = !is_kline && is_agg_trade_event(json);
    std::optional<MarketTick> tick;
    std::optional<KlineRow> row;
    std::optional<AggTradeRow> trade;
    if (is_kline) {
      row = parse_kline(json, &error);
    } else if (is_agg_trade) {
      trade = parse_agg_trade(json, &error);
    } else {
      tick = parse_book_ticker(json, &error);
    }
    if (!tick && !row && !trade) {
      stats_->decode_errors.fetch_add(1, std::memory_order_relaxed);
      if (stats_->decode_errors.load(std::memory_order_relaxed) == 1 &&
          qEnvironmentVariableIsSet("QFT_LIVE_DEBUG")) {
        std::cerr << "first bad message: " << error << " | ";
        for (char c : json.substr(0, 80)) {
          std::cerr << std::hex << std::setw(2) << std::setfill('0')
                    << (static_cast<int>(static_cast<unsigned char>(c)) & 0xFF);
        }
        std::cerr << std::dec << '\n';
      }
      return;
    }
    last_activity_ns_ = steady_ns();
    stale_reported_ = false;
    if (state_->load(std::memory_order_relaxed) == FeedState::Stale) {
      set_state(FeedState::Subscribed);
      std::cerr << "行情已恢复\n";
    }
    stats_->msgs_total.fetch_add(1, std::memory_order_relaxed);
    // 延迟必须用事件时间 E：kline 的 t 是开盘时间，拿它算会凭空多出最多 60s。
    const auto event_ts = row ? row->event_ts : (trade ? trade->event_ts : tick->ts);
    const auto& symbol = row ? row->symbol : (trade ? trade->symbol : tick->symbol);
    stats_->last_msg_ts.store(event_ts, std::memory_order_relaxed);
    // kline 快照用收盘价、aggTrade 用成交价当中间价，只供 UI 展示与延迟测量；
    // bar 与成交分别走 on_kline / on_agg_trade，不进 tick 队列。
    const MarketSnapshot snapshot{event_ts, symbol,
                                  row ? row->close : (trade ? trade->price : tick->bid_price_raw),
                                  row ? row->close : (trade ? trade->price : tick->ask_price_raw)};
    // 单调闸门按事件源分别判定：kline 的 E 与 aggTrade 的 E 交错到达时
    // 不应彼此误报为回退；UI 看到的 latest() 仍由全局单调保证不闪回。
    const char* snapshot_source = row ? "kline" : (trade ? "aggTrade" : "bookTicker");
    if (!throttle_->observe(snapshot, snapshot_source)) {
      stats_->timestamp_regressions.fetch_add(1, std::memory_order_relaxed);
    }
    if (row) {
      if (sink_) sink_->on_kline(*row);
    } else if (trade) {
      if (sink_) sink_->on_agg_trade(*trade);
    } else {
      if (!queue_->try_push(*tick)) {
        stats_->dropped_ticks.fetch_add(1, std::memory_order_relaxed);
      }
      if (sink_) sink_->on_tick(*tick);
    }
  }

  void on_snapshot_tick() {
    stats_->timer_ticks.fetch_add(1, std::memory_order_relaxed);
    const auto current = state_->load(std::memory_order_relaxed);
    const auto now = steady_ns();
    if ((current == FeedState::Subscribed || current == FeedState::Stale) &&
        last_activity_ns_ > 0 && now - last_activity_ns_ >= kStaleThresholdNs) {
      if (current != FeedState::Stale) {
        set_state(FeedState::Stale);
        if (!stale_reported_) {
          std::cerr << "5s 内未收到数据，检查 streams 名称（当前 URL: "
                    << url_.toString(QUrl::RemoveUserInfo).toStdString() << "）\n";
          stale_reported_ = true;
        }
      }
    }
    if (current == FeedState::Stale && last_activity_ns_ > 0 &&
        now - last_activity_ns_ >= kStaleReconnectNs && !reconnect_timer_.isActive()) {
      // 静默 20s：TCP 未断但已无数据，主动 abort 触发错误路径并排重连。
      drop_snapshot();
      set_state(FeedState::Disconnected);
      client_->abort();
      schedule_reconnect();
      last_activity_ns_ = 0;
    }
    if (!sink_) return;
    if (current != FeedState::Subscribed && current != FeedState::Stale) return;
    // QTimer(1000/30 ms) 本身就是节拍器；这里只读单调闸门后的最新快照，
    // 不再做第二层时间窗判断（两层 30Hz 叠加会因抖动丢掉约 1/3 推送）。
    const auto snap = throttle_->latest();
    if (snap.symbol.empty()) return;
    // 断流期间 latest() 仍保留最后一条，若定时器无条件累加就会得到
    // snapshots > msgs_total。只有内容真正变化才算一次推送。
    if (has_emitted_snapshot_ && snap.ts == last_emitted_snapshot_.ts &&
        snap.symbol == last_emitted_snapshot_.symbol &&
        snap.bid_price_raw == last_emitted_snapshot_.bid_price_raw &&
        snap.ask_price_raw == last_emitted_snapshot_.ask_price_raw) {
      return;
    }
    last_emitted_snapshot_ = snap;
    has_emitted_snapshot_ = true;
    stats_->snapshots.fetch_add(1, std::memory_order_relaxed);
    sink_->on_snapshot(snap);
  }

 private:
  void drop_snapshot() noexcept {
    throttle_->clear();
    has_emitted_snapshot_ = false;
  }

  void set_state(FeedState next) {
    state_->store(next, std::memory_order_relaxed);
    if (sink_) sink_->on_state(next);
  }

  void schedule_reconnect() {
    // socketError 与 disconnected 常常成对出现；计时器在跑就不重复排。
    if (stopping_ || reconnect_timer_.isActive()) return;
    stats_->reconnect_count.fetch_add(1, std::memory_order_relaxed);
    reconnect_timer_.start(static_cast<int>(backoff_ms_));
    backoff_ms_ = std::min<std::uint64_t>(backoff_ms_ * 2, 30'000);  // 1s→2s→…→30s
  }

  QUrl url_;
  std::vector<std::string> streams_;
  bool debug_enabled_ = qEnvironmentVariableIsSet("QFT_LIVE_DEBUG");
  std::uint64_t debug_msg_count_ = 0;
  std::map<std::string, std::uint64_t> stream_event_counts_;
  BoundedQueue<MarketTick>* queue_ = nullptr;
  SnapshotThrottle* throttle_ = nullptr;
  MarketDataSink* sink_ = nullptr;
  SharedStats* stats_ = nullptr;
  std::atomic<FeedState>* state_ = nullptr;
  WsClient* client_ = nullptr;
  QTimer reconnect_timer_;
  QTimer snapshot_timer_;
  std::uint64_t backoff_ms_ = 1000;
  std::int64_t last_activity_ns_ = 0;
  MarketSnapshot last_emitted_snapshot_{};
  bool has_emitted_snapshot_ = false;
  bool stale_reported_ = false;
  bool stopping_ = false;
};

}  // namespace

struct BinancePort::Impl {
  explicit Impl(BinanceConfig cfg)
      : config(std::move(cfg)), queue(config.queue_capacity), throttle(config.snapshot_hz) {}

  BinanceConfig config;
  BoundedQueue<MarketTick> queue;
  SnapshotThrottle throttle;
  std::atomic<MarketDataSink*> sink{nullptr};
  std::atomic<FeedState> state{FeedState::Disconnected};
  SharedStats stats;
  std::unique_ptr<QThread> thread;
  Worker* worker = nullptr;
};

BinancePort::BinancePort(BinanceConfig config) : impl_(std::make_unique<Impl>(std::move(config))) {}

BinancePort::~BinancePort() { stop(); }

qft::core::Result<void> BinancePort::start() {
  if (impl_->thread) return qft::core::Result<void>::ok();
  const auto url = websocket_url(impl_->config);
  impl_->worker =
      new Worker(QUrl(QString::fromStdString(url)), impl_->config.streams, &impl_->queue,
                 &impl_->throttle, impl_->sink.load(), &impl_->stats, &impl_->state);
  impl_->thread = std::make_unique<QThread>();
  impl_->worker->moveToThread(impl_->thread.get());
  QObject::connect(impl_->thread.get(), &QThread::started, impl_->worker, &Worker::open);
  QObject::connect(impl_->thread.get(), &QThread::finished, impl_->worker, &QObject::deleteLater);
  impl_->thread->start();
  return qft::core::Result<void>::ok();
}

void BinancePort::stop() noexcept {
  if (!impl_->thread) return;
  QMetaObject::invokeMethod(impl_->worker, "shutdown", Qt::BlockingQueuedConnection);
  impl_->thread->quit();
  impl_->thread->wait();
  impl_->thread.reset();
  impl_->worker = nullptr;
  impl_->queue.close();
  impl_->state.store(FeedState::Disconnected, std::memory_order_relaxed);
  if (auto* s = impl_->sink.load(std::memory_order_relaxed)) s->on_state(FeedState::Disconnected);
}

qft::core::Result<void> BinancePort::subscribe(const std::string& stream) {
  if (impl_->thread) {
    return qft::core::Result<void>::fail(
        qft::core::make_error(qft::core::Status::internal_error, "连接后不支持动态订阅"));
  }
  impl_->config.streams.push_back(stream);
  return qft::core::Result<void>::ok();
}

void BinancePort::unsubscribe(const std::string& stream) {
  if (impl_->thread) return;
  impl_->config.streams.erase(
      std::remove(impl_->config.streams.begin(), impl_->config.streams.end(), stream),
      impl_->config.streams.end());
}

void BinancePort::set_sink(MarketDataSink* sink) { impl_->sink.store(sink); }

FeedState BinancePort::state() const noexcept {
  return impl_->state.load(std::memory_order_relaxed);
}

FeedStats BinancePort::stats() const noexcept {
  FeedStats out;
  out.msgs_total = impl_->stats.msgs_total.load(std::memory_order_relaxed);
  out.decode_errors = impl_->stats.decode_errors.load(std::memory_order_relaxed);
  out.reconnect_count = impl_->stats.reconnect_count.load(std::memory_order_relaxed);
  out.dropped_ticks = impl_->stats.dropped_ticks.load(std::memory_order_relaxed);
  out.timestamp_regressions = impl_->stats.timestamp_regressions.load(std::memory_order_relaxed);
  out.last_msg_ts = impl_->stats.last_msg_ts.load(std::memory_order_relaxed);
  out.snapshots = impl_->stats.snapshots.load(std::memory_order_relaxed);
  out.timer_ticks = impl_->stats.timer_ticks.load(std::memory_order_relaxed);
  out.msgs_per_sec = 0;  // 由 UI 用相邻采样的 msgs_total 差值计算
  return out;
}

MarketSnapshot BinancePort::snapshot() const noexcept { return impl_->throttle.latest(); }

BoundedQueue<MarketTick>& BinancePort::tick_queue() noexcept { return impl_->queue; }

}  // namespace qft::market

#include "binance_feed.moc"
