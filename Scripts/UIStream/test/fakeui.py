"""A stand-in for RammpUI on its stream link (Source/RammpUI/RammpUIStreamProtocol.h), for run.sh with
SOURCE=rammpui: no UE and no X display. It looks and logs as testapp.py does -- four coloured
quadrants, a white marker where the pointer goes down, and every press / drag / release / wheel step
with its pixel position -- so e2e.js checks either the same way.

    fakeui.py [--port 30040] WIDTH HEIGHT
"""
import argparse
import json
import socket
import struct
import threading
import time

HEADER = struct.Struct("<4sII")
FRAME = struct.Struct("<IIIIQQ")


def main():
    p = argparse.ArgumentParser()
    p.add_argument("--port", type=int, default=30040)
    p.add_argument("width", type=int)
    p.add_argument("height", type=int)
    a = p.parse_args()
    W, H = a.width, a.height

    def bgra(hex_rgb):
        r, g, b = (int(hex_rgb[i:i + 2], 16) for i in (1, 3, 5))
        return bytes((b, g, r, 255))

    # testapp.py's quadrants, as RammpUI sends frames: BGRA8, rows packed.
    top = bgra("#d00000") * (W // 2) + bgra("#00b000") * (W - W // 2)
    bottom = bgra("#0000d0") * (W // 2) + bgra("#e0e000") * (W - W // 2)
    base = top * (H // 2) + bottom * (H - H // 2)
    state = {"mark": None, "down": False, "pos": (0, 0), "fps": 0}
    lock = threading.Lock()

    def frame():
        buf = bytearray(base)
        with lock:
            mark = state["mark"]
        if mark:
            x0, y0 = max(mark[0] - 30, 0), max(mark[1] - 30, 0)
            x1, y1 = min(mark[0] + 30, W), min(mark[1] + 30, H)
            white = b"\xff" * (4 * (x1 - x0))
            for y in range(y0, y1):
                buf[(y * W + x0) * 4:(y * W + x1) * 4] = white
        return bytes(buf)

    def log(kind, x, y):
        print(f"{kind} {x} {y}", flush=True)

    def px(m):
        return (int(round(min(max(float(m["x"]), 0.0), 1.0) * (W - 1))),
                int(round(min(max(float(m["y"]), 0.0), 1.0) * (H - 1))))

    def on_message(m, conn_send):
        kind = m.get("type")
        if kind == "start":
            state["fps"] = max(1, int(m.get("fps", 30)))
        elif kind == "stop":
            state["fps"] = 0
        elif kind == "pointer":
            x, y = px(m)
            state["pos"] = (x, y)
            t = m.get("t")
            if t == "d" and not state["down"]:
                state["down"] = True
                with lock:
                    state["mark"] = (x, y)
                log("press", x, y)
            elif t == "m" and state["down"]:
                log("drag", x, y)
            elif t == "u" and state["down"]:
                state["down"] = False
                log("release", x, y)
        elif kind == "wheel":
            x, y = px(m)
            n = int(m.get("n", 0))
            for _ in range(abs(n)):
                log("wheel-down" if n > 0 else "wheel-up", x, y)
        elif kind == "release" and state["down"]:
            state["down"] = False
            log("release", *state["pos"])

    server = socket.create_server(("127.0.0.1", a.port), reuse_port=False)
    print("ready", flush=True)
    while True:
        conn, _ = server.accept()
        conn.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
        send_lock = threading.Lock()
        alive = threading.Event()
        alive.set()

        def send(kind, payload):
            with send_lock:
                conn.sendall(HEADER.pack(b"RUIS", kind, len(payload)) + payload)

        def frames():
            seq = 0
            while alive.is_set():
                fps = state["fps"]
                if not fps:
                    time.sleep(0.02)
                    continue
                try:
                    send(2, FRAME.pack(W, H, W * 4, 1, seq, int(time.monotonic() * 1e6)) + frame())
                except OSError:
                    return
                seq += 1
                time.sleep(1.0 / fps)

        send(1, json.dumps({"version": 1, "width": W, "height": H, "capturing": False}).encode())
        threading.Thread(target=frames, daemon=True).start()
        buf = b""
        while True:
            try:
                chunk = conn.recv(65536)
            except OSError:
                break
            if not chunk:
                break
            buf += chunk
            while len(buf) >= HEADER.size:
                magic, kind, length = HEADER.unpack(buf[:HEADER.size])
                if len(buf) < HEADER.size + length:
                    break
                if magic == b"RUIS" and kind == 16:
                    on_message(json.loads(buf[HEADER.size:HEADER.size + length]), send)
                buf = buf[HEADER.size + length:]
        alive.clear()
        state["fps"] = 0
        conn.close()


if __name__ == "__main__":
    main()
