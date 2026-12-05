#!/usr/bin/env python3
"""本地 WebSocket TCP 中继 + 定时断流，用于 M4 的 30 秒断网验证。

它把 qft-live 的 ws:// 连接真实转发到 Binance wss://，在指定时间窗内
关闭现有连接并拒绝新连接。对被测进程而言等价于断网，但不改动主机网络。

用法：
  python scripts/proxy_outage.py --listen-port 18765 \
      --outage-start 10 --outage-duration 30
  qft-live --ws-base ws://127.0.0.1:18765/ws --streams kline_1m,aggTrade \
      --duration 75 --bars-root <dir>
"""
import argparse
import socket
import ssl
import threading
import time


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--listen-port", type=int, default=18765)
    parser.add_argument("--upstream-host", default="data-stream.binance.vision")
    parser.add_argument("--upstream-port", type=int, default=443)
    parser.add_argument("--outage-start", type=float, default=10.0)
    parser.add_argument("--outage-duration", type=float, default=30.0)
    args = parser.parse_args()

    origin = None
    state = {"outage_started": None, "outage_ended": None}
    condition = threading.Condition()

    def in_outage():
        with condition:
            return (state["outage_started"] is not None
                    and state["outage_ended"] is None)

    def outage_clock():
        """断流计时必须独立于连接：断流期间没有任何活跃 relay 线程。"""
        nonlocal origin
        origin = time.monotonic()
        while True:
            now = time.monotonic()
            with condition:
                if state["outage_started"] is None and now - origin >= args.outage_start:
                    state["outage_started"] = now
                    print(f"OUTAGE START {int(time.time())}", flush=True)
                elif (state["outage_started"] is not None
                      and state["outage_ended"] is None
                      and now - state["outage_started"] >= args.outage_duration):
                    state["outage_ended"] = now
                    print(f"OUTAGE END {int(time.time())}", flush=True)
                    return
            time.sleep(0.05)

    def handle(client):
        if in_outage():
            client.close()
            return
        try:
            raw = socket.create_connection((args.upstream_host, args.upstream_port), timeout=10)
            context = ssl.create_default_context()
            upstream = context.wrap_socket(raw, server_hostname=args.upstream_host)
        except Exception as exc:  # noqa: BLE001 - 中继脚本只记录并关闭
            print(f"UPSTREAM FAIL {exc}", flush=True)
            client.close()
            return
        stop = threading.Event()
        for sock in (client, upstream):
            sock.settimeout(1.0)

        def relay(source, destination):
            try:
                while not stop.is_set():
                    if in_outage():
                        stop.set()  # 断流窗口内掐断现有连接
                        break
                    try:
                        payload = source.recv(65536)
                    except socket.timeout:
                        continue
                    if not payload:
                        break
                    destination.sendall(payload)
            except OSError:
                pass
            finally:
                stop.set()

        left = threading.Thread(target=relay, args=(client, upstream), daemon=True)
        right = threading.Thread(target=relay, args=(upstream, client), daemon=True)
        left.start()
        right.start()
        left.join()
        right.join()
        for sock in (client, upstream):
            try:
                sock.close()
            except OSError:
                pass

    listener = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    listener.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    listener.bind(("127.0.0.1", args.listen_port))
    listener.listen(8)
    print(f"RELAY READY 127.0.0.1:{args.listen_port} -> "
          f"{args.upstream_host}:{args.upstream_port}", flush=True)
    threading.Thread(target=outage_clock, daemon=True).start()
    try:
        while True:
            client, _ = listener.accept()
            threading.Thread(target=handle, args=(client,), daemon=True).start()
    except KeyboardInterrupt:
        pass
    finally:
        listener.close()


if __name__ == "__main__":
    main()
