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

# The streamer's protocol constants are RammpUI's (Source/RammpUI/RammpUIStreamProtocol.h): the
# stand-ins below use the streamer's, so this is what ties both to what RammpUI really speaks.
import re  # noqa: E402
_header = open(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "..", "Source", "RammpUI",
                            "RammpUIStreamProtocol.h")).read()


def _cpp(name):
    return int(re.search(rf"\b{name}\s*=\s*(0x[0-9A-Fa-f]+|\d+)", _header).group(1), 0)


check("the protocol's constants are RammpUI's",
      struct.pack("<I", _cpp("Magic")) == rs.LINK_MAGIC and _cpp("HeaderSize") == rs.LINK_HEADER.size
      and _cpp("FrameHeaderSize") == rs.LINK_FRAME.size and _cpp("DefaultPort") == rs.LINK_DEFAULT_PORT
      and (_cpp("Info"), _cpp("Frame"), _cpp("Json"), _cpp("Bgra8")) ==
      (rs.LINK_INFO, rs.LINK_FRAME_MSG, rs.LINK_JSON, rs.LINK_BGRA8))
check("and so is the most fingers at once", _cpp("MaxTouches") == rs.RammpUILink.MAX_TOUCHES)


class FakeRammpUI:
    """Serves RammpUI's end of the link (Source/RammpUI/RammpUIStreamProtocol.h) on a free port:
    sends INFO and frames when told to, keeps every JSON message the streamer sends."""

    def __init__(self, info=(1080, 1920), touch=True):
        self.auto_info = info  # what RammpUI sends a streamer first (None: nothing, for a refusal)
        self.touch = touch  # its INFO says it takes touches (an older RammpUI's does not)
        self.server = socket.create_server(("127.0.0.1", 0))
        self.port = self.server.getsockname()[1]
        self.received = []
        self.pings = 0  # counted apart: they come every few seconds, whatever else is going on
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
            if self.auto_info:
                self.info(*self.auto_info)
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
                n = rs.LINK_HEADER.size
                while len(buf) >= n:
                    magic, kind, length = rs.LINK_HEADER.unpack(buf[:n])
                    if len(buf) < n + length:
                        break
                    if magic == rs.LINK_MAGIC and kind == rs.LINK_JSON:
                        message = json.loads(buf[n:n + length])
                        if message == {"type": "ping"}:
                            self.pings += 1
                        else:
                            self.received.append(message)
                    buf = buf[n + length:]

    def send(self, kind, payload):
        self.conn.sendall(rs.LINK_HEADER.pack(rs.LINK_MAGIC, kind, len(payload)) + payload)

    def info(self, w, h):
        info = {"version": 1, "width": w, "height": h, "capturing": False}
        if self.touch:
            info["touch"] = True
        self.send(rs.LINK_INFO, json.dumps(info).encode())

    def frame(self, w, h, fill):
        self.send(rs.LINK_FRAME_MSG, rs.LINK_FRAME.pack(w, h, w * 4, rs.LINK_BGRA8, 7, 123) + bytes([fill]) * (w * h * 4))

    def raw(self, data):
        self.conn.sendall(data)

    def drop(self):
        self.accepted.clear()
        try:
            self.conn.shutdown(socket.SHUT_RDWR)
        except OSError:
            pass  # the streamer closed its end first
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
resized = []
link.on_resize = lambda w, h: resized.append((w, h))
link.attach(types.SimpleNamespace(get_by_name=lambda name: src if name == "rammpui" else None), 24)
check("attach asks RammpUI for frames at the stream's fps", wait_for(lambda: {"type": "start", "fps": 24} in ui.received))
ui.frame(540, 960, 7)
check("a frame is pushed into appsrc whole", wait_for(lambda: len(src.pushed) == 1) and src.pushed[0].get_size() == 540 * 960 * 4)
ok, info = src.pushed[0].map(rs.Gst.MapFlags.READ)
check("with its pixels", ok and info.data[:4] == bytes([7]) * 4)
src.pushed[0].unmap(info)
ui.frame(270, 480, 9)
check("a frame of another size is not stretched into the stream: the stream restarts at that size",
      wait_for(lambda: resized == [(270, 480)]) and len(src.pushed) == 1 and (link.width, link.height) == (270, 480))
ui.frame(270, 480, 9)
time.sleep(0.3)
check("and nothing more goes into the old pipeline", len(src.pushed) == 1 and resized == [(270, 480)])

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

# Fingers: as touches, each with its number, to a RammpUI that takes them; a release lifts them all.
before = len(ui.received)
link.touch("d", 0, 0.2, 0.3, None)
link.touch("d", 1, 0.6, 1.4, None)
link.touch("m", 0, 0.25, 0.35, None)
link.touch("u", 1, 0.6, 0.9, None)
link.touch("d", 5, 0.5, 0.5, None)  # a sixth finger: ignored
link.touch("m", 0, float("nan"), 0.5, None)  # dropped
link.release()
check("fingers go to RammpUI as touches, numbered and clamped; a release lifts the rest",
      wait_for(lambda: len(ui.received) >= before + 5) and ui.received[before:] == [
          {"type": "touch", "t": "d", "f": 0, "x": 0.2, "y": 0.3}, {"type": "touch", "t": "d", "f": 1, "x": 0.6, "y": 1.0},
          {"type": "touch", "t": "m", "f": 0, "x": 0.25, "y": 0.35}, {"type": "touch", "t": "u", "f": 1, "x": 0.6, "y": 0.9},
          {"type": "release"}], str(ui.received[before:]))
check("and the link knows none is down after it", link.fingers == set())

# An older RammpUI, whose INFO does not say "touch": the first finger is its mouse, the rest ignored.
ui.touch = False
ui.info(270, 480)
check("an INFO without touch is noticed", wait_for(lambda: not link.ui_touch))
before = len(ui.received)
link.touch("d", 0, 0.5, 0.5, None)
link.touch("d", 1, 0.7, 0.7, None)
link.touch("u", 0, 0.5, 0.6, None)
link.touch("u", 1, 0.7, 0.7, None)
check("then the first finger goes as the mouse, and the others not at all",
      wait_for(lambda: len(ui.received) >= before + 2) and ui.received[before:] == [
          {"type": "pointer", "t": "d", "x": 0.5, "y": 0.5}, {"type": "pointer", "t": "u", "x": 0.5, "y": 0.6}], str(ui.received[before:]))
ui.touch = True
ui.info(270, 480)
check("and touches again once RammpUI says it takes them", wait_for(lambda: link.ui_touch))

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
with link._lock:
    queued = list(link._outbox)
check("and the queue stays bounded", len(queued) <= rs.LINK_SEND_QUEUE + 2, str(len(queued)))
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

# Presses and releases alone, with RammpUI not reading: still bounded, and the last press keeps its release.
ui.reading.clear()
for i in range(4096):
    link.pointer("d" if i % 2 == 0 else "u", 0.5, 0.5, None)
link.pointer("d", 0.2, 0.2, None)
link.pointer("u", 0.3, 0.3, None)
with link._lock:
    queued = list(link._outbox)
pointer_kinds = [m.get("t") for _, m in queued if m.get("t") in ("d", "u")]
check("4096 presses and releases leave the queue bounded", len(queued) <= rs.LINK_SEND_QUEUE + 1, str(len(queued)))
check("and never a press without its release", not pointer_kinds or pointer_kinds[-1] == "u", str(pointer_kinds[-3:]))
ui.reading.set()
wait_for(lambda: not link._outbox, 5)

# Two fingers with RammpUI not reading: each finger that went down still gets its lift, however full
# the queue (a finger left down in RammpUI would hold a list or the view until the next release).
ui.reading.clear()
link.touch("d", 0, 0.1, 0.1, None)
link.touch("d", 1, 0.9, 0.9, None)
for i in range(LOOPS := 4000):
    link.touch("m", i % 2, (i % 100) / 100, 0.5, None)
for i in range(600):  # presses of other fingers fill what moves left free
    link.touch("d" if i % 2 == 0 else "u", 2, 0.5, 0.5, None)
link.touch("u", 0, 0.1, 0.2, None)
link.touch("u", 1, 0.9, 0.8, None)
with link._lock:
    queued = [m for _, m in link._outbox]
# (past the bound, only lifts of what went down: at most one for each finger and the button)
check(f"{LOOPS} finger moves leave the queue bounded", len(queued) <= rs.LINK_SEND_QUEUE + rs.RammpUILink.MAX_TOUCHES + 1, str(len(queued)))
check("and both fingers' lifts are in it",
      {"type": "touch", "t": "u", "f": 0, "x": 0.1, "y": 0.2} in queued and {"type": "touch", "t": "u", "f": 1, "x": 0.9, "y": 0.8} in queued)
ui.reading.set()
wait_for(lambda: not link._outbox, 5)
time.sleep(0.3)  # for the stand-in to read the last of them

# An INFO that is not what it should be drops the link (which comes back); the reader lives on.
for bad in (b"[]", b"not json"):
    n = ui.connections
    time.sleep(0.2)
    ui.send(rs.LINK_INFO, bad)
    check(f"a malformed INFO ({bad.decode()}) drops the link, and it comes back", wait_for(lambda: ui.connections > n, 5))
n, before = ui.connections, len(ui.received)
link.pointer("m", float("nan"), 0.5, None)
link.wheel(3, 0.5, float("inf"), None)
link.pointer("é" * 30000, 0.5, 0.5, None)  # not a pointer kind: would be 180 KB of JSON
link.pointer("m", 0.25, 0.75, None)
check("NaN, infinite coordinates and unknown pointer kinds are dropped, and the link stays up",
      wait_for(lambda: {"type": "pointer", "t": "m", "x": 0.25, "y": 0.75} in ui.received[before:])
      and len(ui.received[before:]) == 1 and ui.connections == n)
time.sleep(0.2)
ui.send(rs.LINK_INFO, b'{"width": null, "height": 960}')
ui.info(600, 800)
check("an INFO with no width is ignored, and the reader lives on to take the next",
      wait_for(lambda: (link.width, link.height) == (600, 800)))

pings = ui.pings
link.PING_SECONDS = 0.3
check("an idle streamer pings, so RammpUI can tell it is alive", wait_for(lambda: ui.pings >= pings + 2, 3))
link.PING_SECONDS = 5.0

link.close()

# RammpUI refusing a second streamer: told once, and not hammered.
ui2 = FakeRammpUI(info=None)
refusing = rs.RammpUILink(ui2.port)
refusing.attach(types.SimpleNamespace(get_by_name=lambda name: FakeAppsrc()), 24)  # someone is watching
ui2.accepted.wait(3)
ui2.send(rs.LINK_INFO, json.dumps({"version": 1, "error": "RammpUI already has a UI streamer"}).encode())
time.sleep(0.5)
ui2.drop()
time.sleep(3)
check("a refused streamer asks again only every 5 s", ui2.connections == 1, str(ui2.connections))
check("and does not count as connected", not refusing.connected)
check("and sends RammpUI nothing, not even a start for its viewers", ui2.received == [], str(ui2.received))
refusing.close()

print(f"{failed} FAILED" if failed else "UNIT PASSED")
sys.exit(1 if failed else 0)
