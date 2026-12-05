#include <qft/market/binance_feed.hpp>
#include <qft/market/tick_recorder.hpp>

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QEventLoop>
#include <QHash>
#include <QDateTime>
#include <QHostAddress>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTimer>

#include <gtest/gtest.h>

#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>

namespace {

QByteArray tick_json(std::int64_t event_ms, int bid, int ask) {
  return QByteArray("{\"s\":\"BTCUSDT\",\"b\":\"") + QByteArray::number(bid) +
         "\",\"B\":\"1\",\"a\":\"" + QByteArray::number(ask) +
         "\",\"A\":\"1\",\"E\":" + QByteArray::number(event_ms) + "}";
}

void send_text(QTcpSocket* socket, const QByteArray& payload) {
  QByteArray frame;
  frame.append(static_cast<char>(0x81));  // FIN + text；服务端帧不掩码
  if (payload.size() < 126) {
    frame.append(static_cast<char>(payload.size()));
  } else {
    frame.append(static_cast<char>(126));
    frame.append(static_cast<char>((payload.size() >> 8) & 0xFF));
    frame.append(static_cast<char>(payload.size() & 0xFF));
  }
  frame.append(payload);
  socket->write(frame);
  socket->flush();
}

// 本地最小 WS 服务：第一次连接发一条 tick 后主动断开，后续连接再发一条，
// 用来验证"断线 -> 退避重连 -> 新会话继续收数"整条链路。
class FakeWsServer : public QTcpServer {
 public:
  using QTcpServer::QTcpServer;

  void incomingConnection(qintptr handle) override {
    ++connections;
    auto* socket = new QTcpSocket(this);
    socket->setSocketDescriptor(handle);
    // 模拟杀网：窗口内连接直接失败（无握手、无 disconnected 优雅流程）。
    // 这正是 socketError 路径，旧版只挂 disconnected 时不会排重连。
    if (refuse_until_ms > 0 && QDateTime::currentMSecsSinceEpoch() < refuse_until_ms) {
      ++refused;
      socket->abort();
      socket->deleteLater();
      return;
    }
    const int connection_id = connections;
    QObject::connect(socket, &QTcpSocket::readyRead, socket, [this, socket, connection_id] {
      buffers[socket].append(socket->readAll());
      auto& rx = buffers[socket];
      const int end = rx.indexOf("\r\n\r\n");
      if (end < 0) return;
      const QByteArray header = rx.left(end);
      rx.remove(0, end + 4);
      const int key_pos = header.indexOf("Sec-WebSocket-Key:");
      if (key_pos < 0) {
        socket->disconnectFromHost();
        return;
      }
      auto key = header.mid(key_pos + 18).trimmed();
      const auto accept = QCryptographicHash::hash(
          key + QByteArrayLiteral("258EAFA5-E914-47DA-95CA-C5AB0DC85B11"),
          QCryptographicHash::Sha1);
      socket->write(QByteArrayLiteral("HTTP/1.1 101 Switching Protocols\r\n"
                                      "Upgrade: websocket\r\nConnection: Upgrade\r\n"
                                      "Sec-WebSocket-Accept: ") +
                    accept.toBase64() + QByteArrayLiteral("\r\n\r\n"));
      socket->flush();
      if (silent) return;
      send_text(socket, tick_json(connection_id == 1 ? 1'735'689'600'123LL
                                                     : 1'735'689'601'123LL,
                                  connection_id == 1 ? 100 : 102,
                                  connection_id == 1 ? 101 : 103));
      if (connection_id == 1) {
        QTimer::singleShot(100, socket, [socket] { socket->disconnectFromHost(); });
      }
    });
    QObject::connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
  }

  int connections = 0;
  int refused = 0;
  qint64 refuse_until_ms = 0;  // 此时间前的新连接直接失败（模拟杀网窗口）
  bool silent = false;  // 只握手不发数据，用来验证 Stale 看门狗

 private:
  QHash<QTcpSocket*, QByteArray> buffers;
};

void spin_until(const std::function<bool()>& done, QEventLoop& loop, QTimer& timeout,
                QTimer& poll, int timeout_ms = 10000) {
  QObject::connect(&poll, &QTimer::timeout, &poll, [&] {
    if (done()) loop.quit();
  });
  QObject::connect(&timeout, &QTimer::timeout, &loop, &QEventLoop::quit);
  poll.start(20);
  timeout.start(timeout_ms);
  loop.exec();
  poll.stop();
  timeout.stop();
}

TEST(MarketReconnect, RefusedConnectionRetriesAndDropConnectionResubscribes) {
  // 路径 A：连接直接被拒（从未进入 Connected，disconnected 不可靠）。
  {
    qft::market::BinanceConfig config;
    config.base_url = "ws://127.0.0.1:9";
    config.streams = {"bookTicker"};
    qft::market::BinancePort port(config);
    ASSERT_TRUE(port.start());
    QEventLoop loop;
    QTimer timeout;
    QTimer poll;
    spin_until([&] { return port.stats().reconnect_count >= 1; }, loop, timeout, poll);
    EXPECT_GE(port.stats().reconnect_count, 1U);
    port.stop();
    EXPECT_EQ(port.state(), qft::market::FeedState::Disconnected);
  }

  // 路径 B：连上后断开，重连后必须收到新 tick。
  FakeWsServer server;
  ASSERT_TRUE(server.listen(QHostAddress::LocalHost, 0));
  qft::market::BinanceConfig config;
  config.base_url = "ws://127.0.0.1:" + std::to_string(server.serverPort());
  config.streams = {"bookTicker"};
  qft::market::BinancePort port(config);
  ASSERT_TRUE(port.start());
  QEventLoop loop;
  QTimer timeout;
  QTimer poll;
  spin_until(
      [&] {
        const auto stats = port.stats();
        return stats.msgs_total >= 2 && stats.reconnect_count >= 1 && server.connections >= 2;
      },
      loop, timeout, poll);
  const auto stats = port.stats();
  port.stop();
  EXPECT_GE(server.connections, 2) << "服务端应收到第二次握手";
  EXPECT_GE(stats.reconnect_count, 1U) << "断线必须排一次重连";
  EXPECT_GE(stats.msgs_total, 2U) << "重连后必须继续收到 tick";
  EXPECT_EQ(port.state(), qft::market::FeedState::Disconnected);
}

TEST(MarketReconnect, SilentStreamBecomesStaleAfterFiveSeconds) {
  FakeWsServer server;
  server.silent = true;
  ASSERT_TRUE(server.listen(QHostAddress::LocalHost, 0));
  qft::market::BinanceConfig config;
  config.base_url = "ws://127.0.0.1:" + std::to_string(server.serverPort());
  config.streams = {"bookTicker"};
  qft::market::BinancePort port(config);
  ASSERT_TRUE(port.start());
  QEventLoop loop;
  QTimer timeout;
  QTimer poll;
  spin_until([&] { return port.state() == qft::market::FeedState::Stale; }, loop, timeout, poll);
  EXPECT_EQ(port.state(), qft::market::FeedState::Stale)
      << "握手成功但 5s 无数据必须置 Stale，不能停在 subscribed";
  port.stop();
}

TEST(MarketReconnect, PersistentStaleForcesReconnect) {
  // TCP 还活着但没有数据：socketError/disconnected 都不会来，必须靠 Stale 看门狗。
  FakeWsServer server;
  server.silent = true;
  ASSERT_TRUE(server.listen(QHostAddress::LocalHost, 0));
  qft::market::BinanceConfig config;
  config.base_url = "ws://127.0.0.1:" + std::to_string(server.serverPort());
  config.streams = {"bookTicker"};
  qft::market::BinancePort port(config);
  ASSERT_TRUE(port.start());
  QEventLoop loop;
  QTimer timeout;
  QTimer poll;
  spin_until([&] {
    return port.stats().reconnect_count >= 1 && server.connections >= 2;
  }, loop, timeout, poll, 30000);
  EXPECT_GE(port.stats().reconnect_count, 1U)
      << "持续 20s 静默必须主动断链重连，不能像长稳那样停摆十几分钟";
  EXPECT_GE(server.connections, 2);
  port.stop();
}

class NoopSink final : public qft::market::MarketDataSink {
 public:
  void on_state(qft::market::FeedState) noexcept override {}
  void on_tick(const qft::market::MarketTick&) noexcept override {}
  void on_snapshot(const qft::market::MarketSnapshot&) noexcept override {}
};

TEST(MarketReconnect, SnapshotPushNeverExceedsDecodedMessages) {
  // 断流时 latest() 仍保留最后一条。30Hz 定时器若无条件计数，就会出现
  // msgs=2 / snapshots=90 的假象；只有内容变化才允许记一次推送。
  FakeWsServer server;
  ASSERT_TRUE(server.listen(QHostAddress::LocalHost, 0));
  qft::market::BinanceConfig config;
  config.base_url = "ws://127.0.0.1:" + std::to_string(server.serverPort());
  config.streams = {"bookTicker"};
  qft::market::BinancePort port(config);
  NoopSink sink;
  port.set_sink(&sink);
  ASSERT_TRUE(port.start());

  QEventLoop loop;
  QTimer timeout;
  QTimer poll;
  spin_until([&] { return port.stats().timer_ticks >= 90; }, loop, timeout, poll, 15000);
  const auto stats = port.stats();
  port.stop();
  EXPECT_GE(stats.msgs_total, 2U);
  EXPECT_LE(stats.snapshots, stats.msgs_total)
      << "30Hz 节拍不能把同一快照重复计入 snapshots";
  EXPECT_LE(stats.snapshots, 4U) << "静默期只应保留真实到达的快照数";
}

// 把收到的 tick 收进录制器，模拟 qft-live 的录制线程；只缓存到 finish 才落盘。
class RecordingSink final : public qft::market::MarketDataSink {
 public:
  explicit RecordingSink(qft::market::TickRecorder* recorder) : recorder_(recorder) {}
  void on_state(qft::market::FeedState) noexcept override {}
  void on_tick(const qft::market::MarketTick& tick) noexcept override {
    (void)recorder_->append(tick);
  }
  void on_snapshot(const qft::market::MarketSnapshot&) noexcept override {}

 private:
  qft::market::TickRecorder* recorder_;
};

TEST(MarketReconnect, OutageRetriesThenResumesAndRecordingVerifies) {
  // 端到端复现"杀网 30 秒"的语义（按 1s→2s→4s 退避缩短到 3s 窗口）：
  // 首连收到 tick → 服务端断开 → 窗口内连接直接失败（socketError 路径）→
  // 窗口结束重连成功再收一条 → 录制文件 verify 通过且无回退/重复段。
  const auto stem = std::filesystem::temp_directory_path() / "qft_live_outage.parquet";
  std::error_code ec;
  std::filesystem::remove(stem, ec);
  {
    FakeWsServer server;
    ASSERT_TRUE(server.listen(QHostAddress::LocalHost, 0));
    qft::market::BinanceConfig config;
    config.base_url = "ws://127.0.0.1:" + std::to_string(server.serverPort());
    config.streams = {"bookTicker"};
    qft::market::BinancePort port(config);
    qft::market::TickRecorder recorder(stem.string(), 64);
    RecordingSink sink(&recorder);
    port.set_sink(&sink);
    ASSERT_TRUE(port.start());

    // 首连断开后（100ms）设置 3s 拒连窗口，覆盖第一次 1s 退避重试；
    // 窗口结束后清除，让下一次退避重试成功。
    QTimer::singleShot(400, &server, [&server] {
      server.refuse_until_ms = QDateTime::currentMSecsSinceEpoch() + 3000;
    });
    QTimer::singleShot(3700, &server, [&server] { server.refuse_until_ms = 0; });

    QEventLoop loop;
    QTimer timeout;
    QTimer poll;
    spin_until(
        [&] {
          const auto stats = port.stats();
          return stats.msgs_total >= 2 && stats.reconnect_count >= 1 && server.refused >= 1;
        },
        loop, timeout, poll, 20000);

    const auto stats = port.stats();
    port.stop();  // 停 IO 线程后再收口录制器
    ASSERT_TRUE(recorder.finish());
    EXPECT_GE(server.refused, 1) << "窗口内必须出现连接直接失败";
    EXPECT_GE(stats.reconnect_count, 1U) << "socketError 路径必须排重连";
    EXPECT_GE(stats.msgs_total, 2U) << "恢复后必须继续收到 tick";

    const auto report = qft::market::verify_ticks(stem.string(), "BTCUSDT");
    ASSERT_TRUE(report.has_value()) << report.error().message;
    EXPECT_GE(report->rows, 2U);
    EXPECT_EQ(report->duplicate_violations, 0U) << "重连不能引入时间戳回退/重复段";
    EXPECT_TRUE(report->ok());
  }
  std::filesystem::remove(stem, ec);
}

}  // namespace

int main(int argc, char** argv) {
  QCoreApplication app(argc, argv);
  testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
