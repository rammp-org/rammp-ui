"""Unit checks for rammpui_stream.py that need no X display, encoder or browser:
/status follows each viewer's media as it comes, goes and comes back. Run by run.sh first."""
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
s.x = types.SimpleNamespace(can_inject=True)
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
print(f"{failed} FAILED" if failed else "UNIT PASSED")
sys.exit(1 if failed else 0)
