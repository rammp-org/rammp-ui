"""Unit checks for rammpui_stream.py that need no X display, encoder, browser or RammpUI: /status
follows each viewer's media as it comes, goes and comes back, and RammpUI's stream link (against a
stand-in for RammpUI) carries frames, size and input, and survives RammpUI restarting. Run by run.sh
first."""
import os
import sys
import types

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
import rammpui_stream as rs  # noqa: E402
from rammpui_stream import GstWebRTC  # noqa: E402

failed = 0


def check(name, cond, extra=""):
    global failed
    print(("ok   " if cond else "FAIL ") + name + (f" -- {extra}" if extra else ""))
    failed += 0 if cond else 1


class FakeLoop:
    def __init__(self):
        self.calls = []

    def call_soon_threadsafe(self, fn, *args):
        self.calls.append((fn.__name__, args))


class FakeWebrtc:
    def __init__(self):
        self.state = GstWebRTC.WebRTCPeerConnectionState.NEW

    def get_property(self, name):
        assert name == "connection-state"
        return self.state


# A Streamer without its X display, GLib thread or pipeline: only what status() and
# _on_connection_state() read.
s = rs.Streamer.__new__(rs.Streamer)
s.loop = FakeLoop()
s.viewers = {}
s.departing = {}
s.args = types.SimpleNamespace(port=8080, fps=30, control=True, key="", max_viewers=4)
s.screen = types.SimpleNamespace(can_inject=True)
s.encoder, s.out_w, s.out_h, s.pipeline = "x264enc", 1080, 1920, object()
s.force_keyframe = lambda: False

v = rs.Viewer("v1", send=lambda msg: None, close=None, address="172.16.204.12")
s.viewers[v.id] = v
w = FakeWebrtc()
State = GstWebRTC.WebRTCPeerConnectionState


def shown():
    return s.status()["viewers"][0]["connected"]


check("a new viewer is not connected", shown() is False)
w.state = State.CONNECTED
s._on_connection_state(w, None, v)
check("its media up: connected", shown() is True)
w.state = State.DISCONNECTED
s._on_connection_state(w, None, v)
check("its media dropped (socket still open): not connected", shown() is False)
check("and it still counts as having connected once (no connect timeout for it)", v.connected is True)
w.state = State.CONNECTED
s._on_connection_state(w, None, v)
check("its media back: connected again", shown() is True)
w.state = State.FAILED
s._on_connection_state(w, None, v)
check("its media failed: not connected", shown() is False)
check("loopback addresses", all(rs.is_loopback(a) for a in ("127.0.0.1", "127.8.9.1", "::1", "::ffff:127.0.0.1")))
check("and others not", not any(rs.is_loopback(a) for a in ("172.16.204.30", "::ffff:10.0.0.1", "fe80::1%eth0", "", "x")))

# ── RammpUI's stream link, against a stand-in for RammpUI (no UE needed) ──────
import json  # noqa: E402
import socket  # noqa: E402
import struct  # noqa: E402
import threading  # noqa: E402
import time  # noqa: E402

rs.Gst.init(None)


class FakeRammpUI:
    """Serves RammpUI's end of the link (Source/RammpUI/RammpUIStreamProtocol.h) on a free port:
    sends INFO and frames when told to, keeps every JSON message the streamer sends."""

    def __init__(self):
        self.server = socket.create_server(("127.0.0.1", 0))
        self.port = self.server.getsockname()[1]
        self.received = []
        self.conn = None
        self.accepted = threading.Event()
        self.reading = threading.Event()  # cleared: stop reading, as a RammpUI whose game thread hangs
        self.reading.set()
        self.connections = 0
        threading.Thread(target=self._serve, daemon=True).start()

    def _serve(self):
        while True:
            try:
                conn, _ = self.server.accept()
            except OSError:
                return
            self.conn = conn
            self.connections += 1
            self.accepted.set()
            buf = b""
            while True:
                self.reading.wait()
                try:
                    chunk = conn.recv(65536)
                except OSError:
                    break
                if not chunk:
                    break
                buf += chunk
                while len(buf) >= 12:
                    magic, kind, length = struct.unpack("<4sII", buf[:12])
                    if len(buf) < 12 + length:
                        break
                    if magic == b"RUIS" and kind == 16:
                        self.received.append(json.loads(buf[12:12 + length]))
                    buf = buf[12 + length:]

    def send(self, kind, payload):
        self.conn.sendall(struct.pack("<4sII", b"RUIS", kind, len(payload)) + payload)

    def info(self, w, h):
        self.send(1, json.dumps({"version": 1, "width": w, "height": h, "capturing": False}).encode())

    def frame(self, w, h, fill):
        self.send(2, struct.pack("<IIIIQQ", w, h, w * 4, 1, 7, 123) + bytes([fill]) * (w * h * 4))

    def raw(self, data):
        self.conn.sendall(data)

    def drop(self):
        self.accepted.clear()
        self.conn.shutdown(socket.SHUT_RDWR)
        self.conn.close()


class FakeAppsrc:
    def __init__(self):
        self.pushed, self.props = [], {}

    def find_property(self, name):
        return None  # as an appsrc before GStreamer 1.20

    def set_property(self, name, value):
        self.props[name] = value

    def emit(self, signal, buf):
        assert signal == "push-buffer"
        self.pushed.append(buf)


def wait_for(cond, timeout=3.0):
    end = time.monotonic() + timeout
    while time.monotonic() < end:
        if cond():
            return True
        time.sleep(0.02)
    return False


ui = FakeRammpUI()
link = rs.RammpUILink(ui.port)
check("the link connects to RammpUI", ui.accepted.wait(3) and wait_for(lambda: link.connected))
ui.info(540, 960)
check("RammpUI's window size is taken from INFO", wait_for(lambda: (link.width, link.height) == (540, 960)))
args = types.SimpleNamespace(fps=24)
check("appsrc caps are the size the stream was sized from",
      "width=540,height=960,framerate=24/1" in link.gst_source(args, (0, 0, 540, 960)))

src = FakeAppsrc()
link.attach(types.SimpleNamespace(get_by_name=lambda name: src if name == "rammpui" else None), 24)
check("attach asks RammpUI for frames at the stream's fps", wait_for(lambda: {"type": "start", "fps": 24} in ui.received))
ui.frame(540, 960, 7)
check("a frame is pushed into appsrc whole", wait_for(lambda: len(src.pushed) == 1) and src.pushed[0].get_size() == 540 * 960 * 4)
ok, info = src.pushed[0].map(rs.Gst.MapFlags.READ)
check("with its pixels", ok and info.data[:4] == bytes([7]) * 4)
src.pushed[0].unmap(info)
ui.frame(270, 480, 9)
caps = src.props.get("caps") if wait_for(lambda: len(src.pushed) == 2) else None
check("a frame of another size changes appsrc's caps", caps is not None
      and (caps.get_structure(0).get_value("width"), caps.get_structure(0).get_value("height")) == (270, 480))

link.pointer("d", 0.25, 1.5, None)
link.pointer("m", 0.5, 0.5, None)
link.pointer("u", 0.5, 0.5, None)
link.wheel(99, 0.1, 0.2, None)
link.pointer("d", 0.5, 0.5, None)
link.release()
link.release()  # nothing held: nothing sent
check("the pointer goes to RammpUI as it came, clamped to the window",
      wait_for(lambda: len(ui.received) >= 7) and ui.received[1:7] == [
          {"type": "pointer", "t": "d", "x": 0.25, "y": 1.0}, {"type": "pointer", "t": "m", "x": 0.5, "y": 0.5},
          {"type": "pointer", "t": "u", "x": 0.5, "y": 0.5}, {"type": "wheel", "n": 20, "x": 0.1, "y": 0.2},
          {"type": "pointer", "t": "d", "x": 0.5, "y": 0.5}, {"type": "release"}])

ui.drop()
check("RammpUI gone: the link notices", wait_for(lambda: not link.connected))
check("and comes back when RammpUI does", ui.accepted.wait(4) and wait_for(lambda: link.connected))
check("asking for frames again, since someone is still watching",
      wait_for(lambda: ui.received.count({"type": "start", "fps": 24}) == 2))
link.detach()
check("detach stops the frames", wait_for(lambda: ui.received[-1] == {"type": "stop"}))

# A RammpUI that stops reading must not hold up the caller (the asyncio loop serving the viewers):
# sends are queued for a thread of their own, moves are dropped first, a release never.
ui.reading.clear()
t0 = time.monotonic()
link.pointer("d", 0.5, 0.5, None)
for i in range(20000):
    link.pointer("m", (i % 100) / 100, 0.5, None)
link.pointer("u", 0.9, 0.9, None)
dt = time.monotonic() - t0
check("20000 pointer events with RammpUI not reading take no time", dt < 1.0, f"{dt:.2f} s")
check("and the queue stays bounded", len(link._outbox) <= rs.LINK_SEND_QUEUE + 2, str(len(link._outbox)))
before = len(ui.received)
ui.reading.set()
check("once RammpUI reads again, the release still arrives",
      wait_for(lambda: {"type": "pointer", "t": "u", "x": 0.9, "y": 0.9} in ui.received[before:], 5))

# Stopped while RammpUI is away: the reconnect must not ask for frames.
link.attach(types.SimpleNamespace(get_by_name=lambda name: src), 24)
wait_for(lambda: ui.received[-1] == {"type": "start", "fps": 24})
n, before = ui.connections, len(ui.received)
ui.drop()
wait_for(lambda: not link.connected)
link.detach()
reconnected = wait_for(lambda: ui.connections > n, 5) and wait_for(lambda: link.connected)
time.sleep(1.0)  # time for a stale start to arrive, if one were sent
check("no frames asked for after a reconnect once nobody watches",
      reconnected and {"type": "start", "fps": 24} not in ui.received[before:], str(ui.received[before:]))

# A frame header that asks for ~4 GiB, or rows that are not what the header says: the link is dropped
# (and comes back), nothing is allocated for it.
n = ui.connections
ui.raw(struct.pack("<4sII", b"RUIS", 2, 0xFFFFFFFF) + struct.pack("<IIIIQQ", 65535, 65535, 262140, 1, 0, 0))
check("a 4 GiB frame header drops the link, and it comes back", wait_for(lambda: ui.connections > n, 5))
n = ui.connections
time.sleep(0.2)
ui.raw(struct.pack("<4sII", b"RUIS", 2, 32 + 100) + struct.pack("<IIIIQQ", 540, 960, 2160, 1, 0, 0) + bytes(100))
check("a frame whose rows are not what it says drops the link too", wait_for(lambda: ui.connections > n, 5))
link.close()

print(f"{failed} FAILED" if failed else "UNIT PASSED")
sys.exit(1 if failed else 0)
