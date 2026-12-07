#!/usr/bin/env python3
"""Stream RammpUI's screen to browsers on the same network, over WebRTC, with optional touch control.

UE's Pixel Streaming does not build for Linux arm64 (Pixel Streaming 2's WebRTC library, EpicRtc,
ships no aarch64 build), so on the Jetson the UI is streamed from outside the engine instead:

    RammpUI's own frames (appsrc) -> H.264 (the Jetson's hardware encoder, nvv4l2h264enc; x264 /
    OpenH264 elsewhere) -> RTP -> tee -> one webrtcbin per viewer

The frames come from RammpUI itself (--source rammpui, the default): it reads back each frame it
presents and hands it over a local link (127.0.0.1:30040, Source/RammpUI/RammpUIStreamProtocol.h),
with a window or without one -- RammpUI started with -RenderOffScreen needs no X server or screen at
all. --source x captures the X display instead (ximagesrc), for a RammpUI built before the link.

One capture and one encode serve every viewer; each viewer gets its own WebRTC connection. The
pipeline runs only while someone is watching. The viewer page and the signalling (offer / answer /
ICE over a WebSocket) are served by this script on one port, with nothing but the standard library
and GStreamer's Python bindings.

Control is optional, and per viewer: a viewer switches it on in the page, if the server allows it
(--control, the default; --no-control for view only), and becomes the one controller -- taking over
from whoever had it, who is told. The controller's pointer goes back over a WebRTC data channel and
is applied by RammpUI itself through its UI (--source rammpui: the real pointer never moves) -- a
mouse as a mouse, and a phone's or tablet's fingers as touches, as RammpUI's own touchscreen's are
(one finger drags a list to scroll it, two pinch) -- or on the X display with XTest (--source x),
as a mouse, where the page makes two fingers a wheel scroll. Nobody else's input is applied.

Run on the Jetson next to RammpUI with rammpui-stream.sh (for --source x it also sets DISPLAY /
XAUTHORITY; the rammp-ui doc/jetson.md has the setup: Streaming the UI to other devices), then open
http://<jetson>:8080/ on a phone, tablet or laptop on the same network.
"""

from __future__ import annotations

import argparse
import asyncio
import base64
import collections
import ctypes
import ctypes.util
import hashlib
import ipaddress
import json
import logging
import math
import os
import secrets
import signal
import socket
import struct
import sys
import threading
import time
from dataclasses import dataclass, field
from pathlib import Path
from urllib.parse import parse_qs, urlsplit

import gi

gi.require_version("Gst", "1.0")
gi.require_version("GstSdp", "1.0")
gi.require_version("GstWebRTC", "1.0")
gi.require_version("GstVideo", "1.0")
from gi.repository import GLib, Gst, GstSdp, GstVideo, GstWebRTC  # noqa: E402

log = logging.getLogger("rammpui-stream")

WWW = Path(__file__).resolve().parent / "www"
WS_GUID = "258EAFA5-E914-47DA-95CA-C5AB0DC85B11"


# ── X display: its size, and input through XTest ─────────────────────────────

class XDisplay:
    """The X display being streamed: its size, and pointer input replayed with XTest.

    Only ever used from the asyncio thread (data-channel messages are handed over to it), so the
    one Xlib connection needs no locking."""

    def __init__(self, name: str):
        self.name = name
        self._x11 = ctypes.CDLL(ctypes.util.find_library("X11") or "libX11.so.6")
        self._x11.XOpenDisplay.restype = ctypes.c_void_p
        self._x11.XOpenDisplay.argtypes = [ctypes.c_char_p]
        for fn in ("XDefaultScreen", "XFlush", "XCloseDisplay"):
            getattr(self._x11, fn).argtypes = [ctypes.c_void_p]
        for fn in ("XDisplayWidth", "XDisplayHeight"):
            getattr(self._x11, fn).argtypes = [ctypes.c_void_p, ctypes.c_int]
        self._dpy = self._x11.XOpenDisplay(name.encode())
        if not self._dpy:
            raise RuntimeError(f"cannot open X display {name!r} (is DISPLAY / XAUTHORITY right?)")
        screen = self._x11.XDefaultScreen(self._dpy)
        self.width = self._x11.XDisplayWidth(self._dpy, screen)
        self.height = self._x11.XDisplayHeight(self._dpy, screen)
        self._xtst = None
        path = ctypes.util.find_library("Xtst") or "libXtst.so.6"
        try:
            self._xtst = ctypes.CDLL(path)
            self._xtst.XTestFakeMotionEvent.argtypes = [ctypes.c_void_p, ctypes.c_int, ctypes.c_int, ctypes.c_int, ctypes.c_ulong]
            self._xtst.XTestFakeButtonEvent.argtypes = [ctypes.c_void_p, ctypes.c_uint, ctypes.c_int, ctypes.c_ulong]
        except OSError:
            log.warning("libXtst not found: remote control is unavailable")
        self.button_down = False

    @property
    def can_inject(self) -> bool:
        return self._xtst is not None

    def pointer(self, kind: str, x: float, y: float, region: tuple[int, int, int, int]):
        """kind 'd' (down), 'm' (move) or 'u' (up); x, y in 0..1 of the streamed region."""
        if not self._xtst:
            return
        rx, ry, rw, rh = region
        px = rx + int(round(min(max(x, 0.0), 1.0) * (rw - 1)))
        py = ry + int(round(min(max(y, 0.0), 1.0) * (rh - 1)))
        self._xtst.XTestFakeMotionEvent(self._dpy, -1, px, py, 0)
        if kind == "d" and not self.button_down:
            self._xtst.XTestFakeButtonEvent(self._dpy, 1, 1, 0)
            self.button_down = True
        elif kind == "u" and self.button_down:
            self._xtst.XTestFakeButtonEvent(self._dpy, 1, 0, 0)
            self.button_down = False
        self._x11.XFlush(self._dpy)

    # XTest has no touches: the page sends fingers only to a source that takes them (hello's "touch").
    touch_input = False

    def touch(self, kind: str, finger: int, x: float, y: float, region: tuple[int, int, int, int]):
        """A finger, from a page that sent one anyway: the first finger as the mouse, the rest ignored."""
        if finger == 0:
            self.pointer(kind, x, y, region)

    MAX_WHEEL_STEPS = 20  # in one message: a burst bigger than this is a bad client, not a scroll

    def wheel(self, steps: int, x: float, y: float, region: tuple[int, int, int, int]):
        """Scroll at x, y (0..1 of the streamed region): `steps` clicks of the wheel, down (the
        content moves up) for positive, up for negative -- X buttons 5 and 4, as a mouse wheel sends
        them. Lists and panels scroll this way, whatever a drag does to what is under it."""
        if not self._xtst or not steps:
            return
        rx, ry, rw, rh = region
        px = rx + int(round(min(max(x, 0.0), 1.0) * (rw - 1)))
        py = ry + int(round(min(max(y, 0.0), 1.0) * (rh - 1)))
        self._xtst.XTestFakeMotionEvent(self._dpy, -1, px, py, 0)
        button = 5 if steps > 0 else 4
        for _ in range(min(abs(int(steps)), self.MAX_WHEEL_STEPS)):
            self._xtst.XTestFakeButtonEvent(self._dpy, button, 1, 0)
            self._xtst.XTestFakeButtonEvent(self._dpy, button, 0, 0)
        self._x11.XFlush(self._dpy)

    def release(self):
        """Let go of a held button (a controller that left, or lost control, mid-drag)."""
        if self._xtst and self.button_down:
            self._xtst.XTestFakeButtonEvent(self._dpy, 1, 0, 0)
            self._x11.XFlush(self._dpy)
            self.button_down = False

    # As a frame source: ximagesrc, which needs nothing else.

    def gst_source(self, args, region: tuple[int, int, int, int]) -> str:
        x, y, w, h = region
        return (f"ximagesrc display-name={self.name} use-damage=false show-pointer={str(args.show_pointer).lower()} "
                f"startx={x} starty={y} endx={x + w - 1} endy={y + h - 1} ! video/x-raw,framerate={args.fps}/1")

    def attach(self, pipeline, fps: int):
        pass

    def detach(self):
        pass

    def close(self):
        self.release()


# ── RammpUI itself: its frames and its input over the local link ─────────────

LINK_HEADER = struct.Struct("<4sII")   # magic, message type, payload length
LINK_FRAME = struct.Struct("<IIIIQQ")  # width, height, stride, format, sequence, capture time (us)
LINK_MAGIC = b"RUIS"
LINK_INFO, LINK_FRAME_MSG, LINK_JSON = 1, 2, 16
LINK_BGRA8 = 1
LINK_DEFAULT_PORT = 30040
LINK_MAX_SIDE = 16384                    # wider or taller than this is no window
LINK_MAX_FRAME_BYTES = 8192 * 8192 * 4   # an 8K BGRA frame; a frame larger is a broken link
LINK_MAX_MESSAGE_BYTES = 1 << 20         # INFO and the rest are small JSON
LINK_SEND_QUEUE = 256                    # messages waiting for RammpUI to read them


class RammpUILink:
    """RammpUI's frames and input, over the link its RammpUIStreamLink serves on 127.0.0.1
    (Source/RammpUI/RammpUIStreamProtocol.h). RammpUI reads back the frames it presents -- with a window
    or without one (-RenderOffScreen) -- and applies the pointer through its own UI (a mouse as a mouse,
    fingers as touches), so no X display is needed and the real pointer never moves.

    Threads: one reads the link and keeps it up, waiting while RammpUI is not running (yet, or again);
    another writes to it, from a bounded queue, so a RammpUI that stops reading blocks only that thread
    -- never the asyncio loop that serves the viewers, nor GStreamer's. Frames are asked for only while
    the pipeline runs (attach / detach), and capture commands are queued under the same lock as the state
    they follow: they reach RammpUI in the order it changed, and a reconnect asks for frames again only
    if someone is still watching."""

    MAX_WHEEL_STEPS = 20
    MAX_TOUCHES = 5  # fingers down at once (RammpUIStreamProtocol.h's MaxTouches); more are ignored
    PING_SECONDS = 5.0  # RammpUI drops a streamer it has not heard from in 15 s (RammpUIStreamProtocol.h)
    can_inject = True  # while the link is down the pointer is dropped: RammpUI is not there to take it
    # The page sends fingers as fingers (hello's "touch"): as touches to a RammpUI whose INFO says it
    # takes them, else the first finger as the mouse (an older RammpUI).
    touch_input = True

    def __init__(self, port: int = LINK_DEFAULT_PORT, size: tuple[int, int] = (1080, 1920)):
        self.port = port
        self.name = f"RammpUI (127.0.0.1:{port})"
        self._size = size  # (width, height): one value, so a reader never sees half of a change
        self.connected = False
        self.button_down = False
        self.fingers = set()  # fingers down, sent as touches
        self.ui_touch = False  # RammpUI takes touches: its INFO says "touch"
        self._lock = threading.Lock()  # guards the socket, its generation, the send queue and _fps
        self._wake = threading.Condition(self._lock)
        self._sock = None
        self._generation = 0  # one per connection: a message goes only to the connection it was queued for
        self._outbox = collections.deque()  # (generation, message)
        self._fps = 0  # frames wanted at this rate; 0: none
        self._held = set()  # what has been pressed without its release queued: "pointer", or a finger (for the queue's bound)
        self._next_caps = None  # the size gst_source wrote into the next appsrc's caps
        self._feed = None  # (appsrc, the size its caps say): one value, so a rebuild never mixes them
        self.on_resize = None  # called (width, height), on the link thread, when frames change size
        self._stop = threading.Event()
        threading.Thread(target=self._run, name="rammpui-link", daemon=True).start()
        threading.Thread(target=self._send_loop, name="rammpui-link-send", daemon=True).start()

    @property
    def width(self) -> int:
        return self._size[0]

    @property
    def height(self) -> int:
        return self._size[1]

    @property
    def size(self) -> tuple[int, int]:
        """RammpUI's window: the Jetson's portrait screen until RammpUI says otherwise."""
        return self._size

    # As a frame source: appsrc, fed by the link.

    def gst_source(self, args, region) -> str:
        # The size the stream was sized from (Streamer._size_outputs), not self.width/height again:
        # INFO can change those meanwhile, on the link thread. _push corrects the caps from the first
        # frame of another size. Live, timestamped as frames arrive. BGRx: RammpUI's BGRA8 with the
        # alpha ignored, as ximagesrc's.
        width, height = region[2], region[3]
        self._next_caps = (width, height)
        return (f"appsrc name=rammpui is-live=true do-timestamp=true format=time block=false "
                f"caps=video/x-raw,format=BGRx,width={width},height={height},framerate={args.fps}/1")

    def attach(self, pipeline, fps: int):
        src = pipeline.get_by_name("rammpui")
        if src.find_property("leaky-type"):  # GStreamer 1.20+: hold no more than the newest frame
            src.set_property("max-buffers", 1)
            Gst.util_set_object_arg(src, "leaky-type", "downstream")
        with self._lock:
            self._fps = fps
            self._post_locked({"type": "start", "fps": fps})
        self._feed = (src, self._next_caps)  # last, and as one value: _push takes both or neither

    def detach(self):
        self._feed = None
        with self._lock:
            self._fps = 0
            self._post_locked({"type": "stop"})

    def _push(self, pixels: bytes, width: int, height: int):
        feed = self._feed
        if feed is None:
            return
        src, size = feed
        if (width, height) != size:
            # Not the size this stream was built for (RammpUI came up after it, or its window changed):
            # stretched to it, the picture would be distorted. No more frames into this pipeline; the
            # streamer restarts the stream at the new size.
            if self._feed is feed:
                self._feed = None
            self._size = (width, height)
            log.info("RammpUI's frames are now %dx%d, not %dx%d", width, height, *size)
            if self.on_resize:
                self.on_resize(width, height)
            return
        src.emit("push-buffer", Gst.Buffer.new_wrapped(pixels))

    # Input, as XDisplay's.

    def pointer(self, kind: str, x: float, y: float, region):
        """kind 'd' (down), 'm' (move) or 'u' (up); x, y in 0..1 of the stream (all of RammpUI's window)."""
        if kind not in ("d", "m", "u") or not (math.isfinite(x) and math.isfinite(y)):
            return  # anything else is a broken page's: NaN is not JSON, and RammpUI would drop the link over it
        if kind == "d":
            self.button_down = True
        elif kind == "u":
            self.button_down = False
        self._post({"type": "pointer", "t": kind, "x": min(max(x, 0.0), 1.0), "y": min(max(y, 0.0), 1.0)})

    def touch(self, kind: str, finger: int, x: float, y: float, region):
        """Finger `finger` (0..MAX_TOUCHES-1) down ('d'), moved ('m') or lifted ('u') at x, y (0..1 of the
        stream): a touch in RammpUI, as its own touchscreen's. An older RammpUI, without touches, gets the
        first finger as the mouse."""
        if kind not in ("d", "m", "u") or not (math.isfinite(x) and math.isfinite(y)):
            return
        if not isinstance(finger, int) or not 0 <= finger < self.MAX_TOUCHES:
            return
        if not self.ui_touch:
            if finger == 0:
                self.pointer(kind, x, y, region)
            return
        if kind == "d":
            self.fingers.add(finger)
        elif kind == "u":
            self.fingers.discard(finger)
        self._post({"type": "touch", "t": kind, "f": finger, "x": min(max(x, 0.0), 1.0), "y": min(max(y, 0.0), 1.0)})

    def wheel(self, steps: int, x: float, y: float, region):
        """Scroll at x, y: positive steps scroll down (the content moves up), as XDisplay.wheel."""
        if not (math.isfinite(x) and math.isfinite(y)):
            return
        steps = max(-self.MAX_WHEEL_STEPS, min(self.MAX_WHEEL_STEPS, int(steps)))
        if steps:
            self._post({"type": "wheel", "n": steps, "x": min(max(x, 0.0), 1.0), "y": min(max(y, 0.0), 1.0)})

    def release(self):
        if self.button_down or self.fingers:
            self._post({"type": "release"})  # lets go of the button and lifts every finger
            self.button_down = False
            self.fingers.clear()

    def close(self):
        self.release()
        self._stop.set()
        with self._lock:
            sock = self._sock
            self._wake.notify_all()
        if sock:
            try:
                sock.shutdown(socket.SHUT_RDWR)  # ends the reader, and a send stuck on a RammpUI not reading
            except OSError:
                pass

    # Sending: a queue and a thread of its own.

    @staticmethod
    def _ends_press(msg: dict) -> bool:
        return msg["type"] == "release" or (msg["type"] in ("pointer", "touch") and msg["t"] == "u")

    @staticmethod
    def _press_key(msg: dict):
        """What a press or its release is of: the mouse button, or a finger."""
        return "pointer" if msg["type"] == "pointer" else ("touch", msg["f"])

    def _releases_held(self, msg: dict) -> bool:
        """A release, or a lift, of something whose press went into the queue."""
        return bool(self._held) if msg["type"] == "release" else self._press_key(msg) in self._held

    @staticmethod
    def _droppable(msg: dict) -> bool:
        """A move or a wheel step: superseded by the next. Presses, releases and capture commands are not."""
        return msg["type"] == "wheel" or (msg["type"] in ("pointer", "touch") and msg["t"] == "m")

    def _post(self, msg: dict):
        with self._lock:
            self._post_locked(msg)

    def _post_locked(self, msg: dict):
        if self._sock is None:
            return  # RammpUI is not there: nothing to tell it (frames are asked for again when it is)
        kind = msg["type"]
        if kind in ("start", "stop"):
            # Only the newest capture command matters: the last one queued is replaced, never added to.
            for i in range(len(self._outbox) - 1, -1, -1):
                if self._outbox[i][1]["type"] in ("start", "stop"):
                    del self._outbox[i]
                    break
        elif len(self._outbox) >= LINK_SEND_QUEUE:
            # RammpUI is not reading. Moves and wheel steps go first; then presses are refused, and a
            # release is taken only for a press that went in -- so the queue stays bounded, and no press
            # is ever left without its release.
            kept = [item for item in self._outbox if not self._droppable(item[1])]
            self._outbox.clear()
            self._outbox.extend(kept)
            if len(self._outbox) >= LINK_SEND_QUEUE and not (self._ends_press(msg) and self._releases_held(msg)):
                return
        if kind in ("pointer", "touch") and msg["t"] == "d":
            self._held.add(self._press_key(msg))
        elif kind == "release":
            self._held.clear()
        elif self._ends_press(msg):
            self._held.discard(self._press_key(msg))
        self._outbox.append((self._generation, msg))
        self._wake.notify()

    def _send_loop(self):
        last_sent = time.monotonic()
        while True:
            with self._lock:
                while not self._outbox and not self._stop.is_set():
                    # Nothing to say for a while: a ping, so RammpUI knows this streamer is alive.
                    if self._sock is not None and time.monotonic() - last_sent >= self.PING_SECONDS:
                        self._outbox.append((self._generation, {"type": "ping"}))
                        break
                    self._wake.wait(timeout=self.PING_SECONDS / 2)
                if self._stop.is_set():
                    return
                generation, msg = self._outbox.popleft()
                sock = self._sock if generation == self._generation else None
            if sock is None:
                continue  # queued for a connection that has gone
            try:
                data = json.dumps(msg, separators=(",", ":"), allow_nan=False).encode()
            except ValueError:
                continue  # not JSON RammpUI can read: not sent
            try:
                sock.sendall(LINK_HEADER.pack(LINK_MAGIC, LINK_JSON, len(data)) + data)
                last_sent = time.monotonic()
            except OSError:
                pass  # the reader sees the link go, and reconnects

    # Reading, and keeping the link up.

    def _run(self):
        waiting_logged = False
        self._refused_logged = False
        while not self._stop.is_set():
            try:
                sock = socket.create_connection(("127.0.0.1", self.port), timeout=2)
            except OSError:
                if not waiting_logged:
                    log.info("waiting for RammpUI's stream link on 127.0.0.1:%d (is RammpUI running?)", self.port)
                    waiting_logged = True
                self._stop.wait(1.0)
                continue
            waiting_logged = False
            sock.settimeout(None)
            sock.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
            retry_in = 1.0
            try:
                self._read(sock)
            except _Refused as exc:
                # Another streamer has RammpUI's link: told once, and asked again less often.
                if not self._refused_logged:
                    log.warning("RammpUI refused this streamer: %s (asking again every 5 s)", exc)
                    self._refused_logged = True
                retry_in = 5.0
            except (OSError, ValueError) as exc:
                if not self._stop.is_set():
                    log.warning("RammpUI's stream link: %s", exc)
            except Exception:  # noqa: BLE001 -- whatever it was, the link thread must live on
                log.exception("RammpUI's stream link failed")
            with self._lock:
                self._sock = None
                self._outbox.clear()
                self._held.clear()
            self.connected = False
            self.button_down = False
            self.fingers.clear()
            try:
                # Both ways first: a close alone does not wake a sendall the sender thread is blocked in.
                sock.shutdown(socket.SHUT_RDWR)
            except OSError:
                pass
            try:
                sock.close()
            except OSError:
                pass
            if not self._stop.is_set():
                if retry_in == 1.0:
                    log.info("RammpUI's stream link closed; reconnecting")
                self._stop.wait(retry_in)

    def _accepted(self, sock):
        """RammpUI's first INFO without an error: this streamer has the link. Only now is it open for
        sending -- a refused streamer sends nothing, so RammpUI can close it cleanly -- and are frames asked
        for again if someone is watching."""
        with self._lock:
            self._generation += 1
            self._sock = sock
            self._outbox.clear()
            if self._fps:  # RammpUI came back while someone is watching: ask again
                self._post_locked({"type": "start", "fps": self._fps})
        self.connected = True
        self._refused_logged = False  # refused again later: said again
        log.info("connected to %s", self.name)

    def _read(self, sock):
        header = bytearray(LINK_HEADER.size)
        frame_header = bytearray(LINK_FRAME.size)
        rows = bytearray()  # reused while frames keep their size: no allocation a frame
        accepted = False
        while not self._stop.is_set():
            _recv_exactly(sock, header)
            magic, kind, length = LINK_HEADER.unpack(header)
            if magic != LINK_MAGIC:
                raise ValueError("it is not speaking RammpUI's stream protocol")
            if kind == LINK_FRAME_MSG:
                # Checked before anything the length asks for is allocated: the declared length must be
                # a frame header and exactly the rows it describes, of a plausible size.
                if not LINK_FRAME.size <= length <= LINK_FRAME.size + LINK_MAX_FRAME_BYTES:
                    raise ValueError(f"a {length}-byte frame")
                _recv_exactly(sock, frame_header)
                width, height, stride, fmt, _seq, _t_us = LINK_FRAME.unpack(frame_header)
                rows_length = length - LINK_FRAME.size
                if not (0 < width <= LINK_MAX_SIDE and 0 < height <= LINK_MAX_SIDE and stride * height == rows_length):
                    raise ValueError(f"a frame that is not what it says ({width}x{height}, stride {stride}, "
                                     f"{rows_length} bytes)")
                if len(rows) != rows_length:
                    rows = bytearray(rows_length)
                _recv_exactly(sock, rows)
                if fmt != LINK_BGRA8 or stride < width * 4:
                    log.warning("RammpUI sent a frame this streamer cannot read (format %d, %dx%d, stride %d)",
                                fmt, width, height, stride)
                    continue
                if stride != width * 4:  # not from RammpUI today: its rows are packed
                    packed = b"".join(rows[y * stride:y * stride + width * 4] for y in range(height))
                else:
                    packed = bytes(rows)  # bytes, not the bytearray: PyGObject wraps bytes ~100x faster
                self._push(packed, width, height)
            else:
                if length > LINK_MAX_MESSAGE_BYTES:
                    raise ValueError(f"a {length}-byte message")
                payload = bytearray(length)
                _recv_exactly(sock, payload)
                if kind == LINK_INFO:
                    info = json.loads(payload)
                    if not isinstance(info, dict):
                        raise ValueError(f"an INFO that is not an object: {info!r:.80}")
                    if info.get("error"):
                        raise _Refused(str(info["error"]))
                    try:
                        w, h = int(info.get("width") or 0), int(info.get("height") or 0)
                    except (TypeError, ValueError):
                        raise ValueError(f"an INFO whose size is not one: {info!r:.120}") from None
                    if 0 < w <= LINK_MAX_SIDE and 0 < h <= LINK_MAX_SIDE and (w, h) != self._size:
                        log.info("RammpUI's window is %dx%d", w, h)
                        self._size = (w, h)
                    touch = info.get("touch") is True
                    if touch != self.ui_touch:
                        self.ui_touch = touch
                        if not touch:
                            log.info("this RammpUI takes no touches: a viewer's first finger is its mouse")
                    if not accepted:
                        accepted = True
                        self._accepted(sock)
                # Anything else: a newer RammpUI's message, ignored.


class _Refused(Exception):
    """RammpUI turned this streamer away (it has another): its reason."""


def _recv_exactly(sock, buf: bytearray):
    view = memoryview(buf)
    while len(view):
        n = sock.recv_into(view)
        if n == 0:
            raise ConnectionError("RammpUI closed the link")
        view = view[n:]


# ── the GStreamer side ───────────────────────────────────────────────────────

ENCODERS = ("nvv4l2h264enc", "x264enc", "openh264enc")


def pick_encoder(wanted: str) -> str:
    if wanted != "auto":
        if not Gst.ElementFactory.find(wanted):
            raise RuntimeError(f"encoder {wanted} is not installed")
        return wanted
    for name in ENCODERS:
        if Gst.ElementFactory.find(name):
            return name
    raise RuntimeError("no H.264 encoder: install nvidia-l4t-gstreamer (Jetson), "
                       "gstreamer1.0-plugins-ugly (x264) or gstreamer1.0-plugins-bad (openh264)")


def _has_property(factory: str, prop: str) -> bool:
    """Whether an element of this factory has this property (older JetPacks' encoders lack some)."""
    element = Gst.ElementFactory.make(factory)
    return element is not None and element.find_property(prop) is not None


def encode_chain(encoder: str, width: int, height: int, fps: int, kbps: int) -> str:
    """Raw frames from ximagesrc (BGRx) -> constrained-baseline H.264 byte-stream, a keyframe every
    2 s (and on request, when a viewer joins). Baseline: every browser decodes it."""
    gop = max(1, 2 * fps)
    if encoder == "nvv4l2h264enc":
        # nvvidconv: system-memory BGRx into NVMM NV12 (and the scale) on the VIC, not the CPU.
        # poc-type=2: picture order is decode order, which the stream then says. Without it a decoder
        # may hold decoded frames back in case one comes out of order (none ever does: no B-frames),
        # and the Jetson's own did -- 4 to 10 frames, 0.15-0.4 s of delay.
        poc = " poc-type=2" if _has_property("nvv4l2h264enc", "poc-type") else ""
        return (f"nvvidconv ! video/x-raw(memory:NVMM),format=NV12,width={width},height={height} ! "
                f"nvv4l2h264enc name=enc bitrate={kbps * 1000} control-rate=1 profile=0 "
                f"iframeinterval={gop} idrinterval={gop} insert-sps-pps=true maxperf-enable=true "
                f"preset-level=1{poc} ! video/x-h264,stream-format=byte-stream")
    raw = f"videoconvert ! videoscale ! video/x-raw,format=I420,width={width},height={height}"
    if encoder == "x264enc":
        return (f"{raw} ! "
                f"x264enc name=enc tune=zerolatency speed-preset=ultrafast bitrate={kbps} "
                f"key-int-max={gop} ! video/x-h264,profile=constrained-baseline,stream-format=byte-stream")
    return (f"{raw} ! "
            f"openh264enc name=enc bitrate={kbps * 1000} gop-size={gop} complexity=low ! "
            f"video/x-h264,stream-format=byte-stream")


@dataclass
class Viewer:
    id: str
    send: callable                      # send(dict) to this viewer's WebSocket, from any thread
    close: callable = None              # close its WebSocket (then it reconnects), from any thread
    queue: Gst.Element | None = None
    webrtc: Gst.Element | None = None
    tee_pad: Gst.Pad | None = None
    channel: object = None
    controlling: bool = False
    connected: bool = False             # its media has come up at least once (the connect timeout's test)
    media_up: bool = False              # its media is up now (what /status reports)
    joined: float = field(default_factory=time.monotonic)
    address: str = ""                   # where its signalling socket came from


class Streamer:
    """One capture + encode shared by every viewer; a webrtcbin per viewer, added and removed while
    the pipeline plays. GStreamer runs on its own GLib main loop thread; everything that touches the
    pipeline's structure is done there (GLib.idle_add)."""

    def __init__(self, args, screen, loop: asyncio.AbstractEventLoop):
        self.args = args
        self.screen = screen  # what is streamed and gets the input: a RammpUILink or an XDisplay
        self.loop = loop
        if isinstance(screen, RammpUILink):
            screen.on_resize = lambda w, h: loop.call_soon_threadsafe(self._restart_for_size, w, h)
        self.encoder = pick_encoder(args.encoder)
        self._size_outputs()
        self.pipeline: Gst.Pipeline | None = None
        self.tee: Gst.Element | None = None
        self.enc: Gst.Element | None = None
        self.viewers: dict[str, Viewer] = {}
        # Viewers that have left but whose elements are still in the pipeline (removed on the GLib
        # thread a moment later): their late errors are still theirs, not the shared pipeline's.
        self.departing: dict[str, Viewer] = {}
        self.glib = GLib.MainLoop()
        threading.Thread(target=self.glib.run, name="glib", daemon=True).start()
        self._stop_timer = None
        self._broadcast_due = False

    # -- pipeline life ------------------------------------------------------

    def _sizes(self) -> tuple[tuple[int, int, int, int], int, int]:
        """The region streamed and the stream's size (even, scaled), from the screen's size now. Pure:
        any thread may ask."""
        if self.args.region:
            region = tuple(int(v) for v in self.args.region.split(","))
        else:
            width, height = getattr(self.screen, "size", None) or (self.screen.width, self.screen.height)
            region = (0, 0, width, height)
        out_w = max(2, int(round(region[2] * self.args.scale / 2)) * 2)
        out_h = max(2, int(round(region[3] * self.args.scale / 2)) * 2)
        return region, out_w, out_h

    def planned_size(self) -> tuple[int, int]:
        """The stream's size: the running pipeline's, else the one the next would have. Read-only (the
        pipeline's own sizes are the GLib thread's)."""
        if self.pipeline is not None:
            return self.out_w, self.out_h
        _, out_w, out_h = self._sizes()
        return out_w, out_h

    def _size_outputs(self):
        """Sizes the next pipeline, from the screen's size now (RammpUI's window is known only once
        RammpUI is up, so this is done for each pipeline)."""
        self.region, self.out_w, self.out_h = self._sizes()

    def _build(self):
        a = self.args
        self._size_outputs()
        x, y, w, h = self.region
        desc = (f"{self.screen.gst_source(a, self.region)} ! "
                # Newest frame only: if the encoder falls behind, a frame is dropped, not queued.
                f"queue leaky=downstream max-size-buffers=1 max-size-bytes=0 max-size-time=0 ! "
                f"{encode_chain(self.encoder, self.out_w, self.out_h, a.fps, a.bitrate)} ! "
                f"h264parse config-interval=-1 ! "
                f"rtph264pay config-interval=-1 pt=96 mtu=1200 ! "
                f"application/x-rtp,media=video,encoding-name=H264,payload=96,clock-rate=90000 ! "
                f"tee name=t allow-not-linked=true")
        log.info("pipeline: %s", desc)
        self.pipeline = Gst.parse_launch(desc)
        self.tee = self.pipeline.get_by_name("t")
        self.enc = self.pipeline.get_by_name("enc")
        bus = self.pipeline.get_bus()
        bus.add_signal_watch()
        bus.connect("message::error", self._on_error)
        bus.connect("message::warning", lambda _b, m: log.warning("gstreamer: %s", m.parse_warning()[0].message))
        self.pipeline.set_state(Gst.State.PLAYING)
        self.screen.attach(self.pipeline, a.fps)
        log.info("streaming %dx%d of %s (from %dx%d at %d,%d), %d fps, %d kbit/s, %s",
                 self.out_w, self.out_h, self.screen.name, w, h, x, y, a.fps, a.bitrate, self.encoder)

    def _viewer_of(self, obj) -> Viewer | None:
        """The viewer whose own elements (its queue, its webrtcbin and what is inside it) obj is."""
        while obj is not None:
            for v in list(self.viewers.values()) + list(self.departing.values()):
                if obj == v.webrtc or obj == v.queue:
                    return v
            obj = obj.get_parent()
        return None

    def _on_error(self, _bus, msg):
        err, dbg = msg.parse_error()
        # An error can still be on the bus after its element left the pipeline (a viewer's, removed
        # a moment ago): it concerns nobody still watching.
        root = msg.src
        while root is not None and root.get_parent() is not None:
            root = root.get_parent()
        if root != self.pipeline:
            log.debug("ignoring an error from an element no longer in the pipeline: %s", err.message)
            return
        owner = self._viewer_of(msg.src)
        if owner is not None and owner.id in self.departing:
            log.debug("viewer %s (leaving): %s", owner.id, err.message)
            return
        if owner is not None:
            # One viewer's connection failed (its peer went away, say, and its SCTP association with
            # it): only that viewer is dropped -- its page reconnects -- and everyone else watches on.
            log.warning("viewer %s: its connection failed (%s); dropping it", owner.id, err.message)
            self.loop.call_soon_threadsafe(self.media_lost, owner.id, True)
            owner.send({"type": "error", "message": "the video connection failed; reconnecting"})
            if owner.close:
                owner.close()
            return
        log.error("gstreamer error: %s (%s)", err.message, dbg)
        # The shared capture or encoder failed: drop everyone. Each page reconnects, and the first to
        # come back starts a fresh pipeline.
        for v in list(self.viewers.values()):
            v.send({"type": "error", "message": f"stream failed: {err.message}"})
            if v.close:
                v.close()
        GLib.idle_add(self._teardown)

    def _teardown(self):
        if self.pipeline:
            self.screen.detach()
            self.pipeline.get_bus().remove_signal_watch()
            self.pipeline.set_state(Gst.State.NULL)
            self.pipeline = self.tee = self.enc = None
        for v in list(self.viewers.values()):  # the asyncio thread may add or drop viewers meanwhile
            v.queue = v.webrtc = v.tee_pad = v.channel = None
            v.connected = v.media_up = False
        self.departing.clear()
        log.info("pipeline stopped")
        return False

    def _maybe_stop(self):
        self._stop_timer = None
        if not self.viewers and self.pipeline:
            self._teardown()
        return False

    def _restart_for_size(self, width: int, height: int):
        """RammpUI's frames changed size (asyncio thread): the stream is restarted at the new size. Every
        viewer is closed and reconnects, its page told why, and the first back builds the new pipeline."""
        log.info("restarting the stream at RammpUI's new size, %dx%d", width, height)
        for v in list(self.viewers.values()):
            v.send({"type": "error", "message": "RammpUI's window changed size; reconnecting"})
            if v.close:
                v.close()
        GLib.idle_add(self._teardown)

    def force_keyframe(self):
        if self.enc:
            self.enc.get_static_pad("src").send_event(
                GstVideo.video_event_new_upstream_force_key_unit(Gst.CLOCK_TIME_NONE, True, 0))
        return False

    # -- viewers --------------------------------------------------------------

    def add_viewer(self, viewer: Viewer):
        self.viewers[viewer.id] = viewer
        GLib.idle_add(self._add_viewer, viewer)

    def _add_viewer(self, v: Viewer):
        if self._stop_timer:
            GLib.source_remove(self._stop_timer)
            self._stop_timer = None
        if not self.pipeline:
            try:
                self._build()
            except GLib.Error as exc:
                log.error("cannot build the pipeline: %s", exc)
                v.send({"type": "error", "message": f"cannot start the stream: {exc}"})
                return False
        v.queue = Gst.ElementFactory.make("queue")
        # Leaky: a viewer whose connection stalls must not fill its queue and block the shared tee
        # (freezing everyone). Its oldest packets go instead; its decoder asks for a keyframe (PLI),
        # which the payloader passes up to the encoder.
        Gst.util_set_object_arg(v.queue, "leaky", "downstream")
        v.queue.set_property("max-size-buffers", 0)
        v.queue.set_property("max-size-bytes", 0)
        v.queue.set_property("max-size-time", 500 * Gst.MSECOND)
        v.webrtc = Gst.ElementFactory.make("webrtcbin")
        v.webrtc.set_property("bundle-policy", GstWebRTC.WebRTCBundlePolicy.MAX_BUNDLE)
        if self.args.stun:
            v.webrtc.set_property("stun-server", self.args.stun)
        self.pipeline.add(v.queue)
        self.pipeline.add(v.webrtc)
        v.queue.link(v.webrtc)
        v.webrtc.connect("on-ice-candidate", lambda _w, mline, cand: v.send(
            {"type": "ice", "candidate": cand, "sdpMLineIndex": mline}))
        v.webrtc.connect("notify::connection-state", self._on_connection_state, v)
        # Bring the new branch up to PLAYING first, and only then link it to the running tee: linked
        # first, the tee's next frames meet a queue still flushing, and the branch could come up
        # with no media flowing into it at all (seen: a viewer connected, with no RTP, for good).
        v.webrtc.sync_state_with_parent()
        v.queue.sync_state_with_parent()
        v.tee_pad = self.tee.request_pad_simple("src_%u") if hasattr(self.tee, "request_pad_simple") \
            else self.tee.get_request_pad("src_%u")
        v.tee_pad.link(v.queue.get_static_pad("sink"))
        trans = v.webrtc.emit("get-transceiver", 0)
        if trans:
            trans.set_property("direction", GstWebRTC.WebRTCRTPTransceiverDirection.SENDONLY)
        # The input channel, created before the offer so the offer carries it.
        v.channel = v.webrtc.emit("create-data-channel", "input", None)
        if v.channel:
            v.channel.connect("on-message-string", lambda _c, text: self.loop.call_soon_threadsafe(
                self.on_input, v.id, text))
            # The input channel can close by itself while the video goes on: a held button could then
            # never be released. Treat it as the connection gone: let go, drop control, and close the
            # socket so the page reconnects with a working channel.
            v.channel.connect("on-close", lambda _c: self.loop.call_soon_threadsafe(self.channel_closed, v.id))
        promise = Gst.Promise.new_with_change_func(self._on_offer, v)
        v.webrtc.emit("create-offer", None, promise)
        return False

    def _on_offer(self, promise, v: Viewer):
        promise.wait()
        reply = promise.get_reply()
        offer = reply.get_value("offer") if reply else None
        if offer is None or v.webrtc is None:
            v.send({"type": "error", "message": "could not create an offer"})
            return
        v.webrtc.emit("set-local-description", offer, Gst.Promise.new())
        v.send({"type": "offer", "sdp": offer.sdp.as_text()})

    def _on_connection_state(self, webrtc, _pspec, v: Viewer):
        state = webrtc.get_property("connection-state")
        log.info("viewer %s: %s", v.id, state.value_nick)
        if state == GstWebRTC.WebRTCPeerConnectionState.CONNECTED:
            v.media_up = True
        elif state in (GstWebRTC.WebRTCPeerConnectionState.DISCONNECTED, GstWebRTC.WebRTCPeerConnectionState.FAILED,
                       GstWebRTC.WebRTCPeerConnectionState.CLOSED):
            v.media_up = False
        if state == GstWebRTC.WebRTCPeerConnectionState.CONNECTED and not v.connected:
            v.connected = True
            # Its first frame must be a keyframe, not mid-GOP. Asked for more than once: the first
            # request can land before the new viewer's SRTP is up, and then that keyframe is lost to
            # it and it would wait for the next one in the GOP (and some encoders' GOP keyframes are
            # not IDR frames a new decoder can start on).
            for delay_ms in (0, 300, 1000, 2500):
                GLib.timeout_add(delay_ms, self.force_keyframe)
        elif state in (GstWebRTC.WebRTCPeerConnectionState.DISCONNECTED,
                       GstWebRTC.WebRTCPeerConnectionState.FAILED,
                       GstWebRTC.WebRTCPeerConnectionState.CLOSED):
            # The media (and the input channel with it) can go while the signalling socket stays: let
            # go of a held button at once, and give up control unless it is only a blip (DISCONNECTED
            # can recover by itself). On the asyncio thread, which owns the X connection.
            lost = state != GstWebRTC.WebRTCPeerConnectionState.DISCONNECTED
            self.loop.call_soon_threadsafe(self.media_lost, v.id, lost)
            if lost and v.id in self.viewers and v.close:
                # Gone for good: close its socket too, so the page reconnects with a fresh
                # connection instead of holding a viewer slot (and the pipeline) with a dead one.
                v.send({"type": "error", "message": "the video connection closed; reconnecting"})
                v.close()

    def on_answer(self, viewer_id: str, sdp: str):
        v = self.viewers.get(viewer_id)
        if not v:
            return
        def apply():
            if v.webrtc is None:
                return False
            res, msg = GstSdp.SDPMessage.new_from_text(sdp)
            if res != GstSdp.SDPResult.OK:
                v.send({"type": "error", "message": "bad answer"})
                return False
            answer = GstWebRTC.WebRTCSessionDescription.new(GstWebRTC.WebRTCSDPType.ANSWER, msg)
            v.webrtc.emit("set-remote-description", answer, Gst.Promise.new())
            return False
        GLib.idle_add(apply)

    def on_ice(self, viewer_id: str, candidate: str, mline: int):
        v = self.viewers.get(viewer_id)
        if v and candidate:
            GLib.idle_add(lambda: (v.webrtc and v.webrtc.emit("add-ice-candidate", mline, candidate)) and False)

    def remove_viewer(self, viewer_id: str):
        v = self.viewers.get(viewer_id)
        if v:
            # Into departing before out of viewers: _on_error (on the GLib thread) looks in viewers
            # and then departing, so the viewer is found in one or the other throughout. Out of both
            # for a moment, an error from its elements would be taken for the shared pipeline's.
            self.departing[v.id] = v
            self.viewers.pop(viewer_id, None)
            GLib.idle_add(self._remove_viewer, v)

    def _remove_viewer(self, v: Viewer):
        if not (self.pipeline and v.tee_pad):
            self.departing.pop(v.id, None)
        if self.pipeline and v.tee_pad:
            pad = v.tee_pad

            def unlink(p, _info):
                p.unlink(v.queue.get_static_pad("sink"))
                GLib.idle_add(self._drop_elements, v, p)
                return Gst.PadProbeReturn.REMOVE
            pad.add_probe(Gst.PadProbeType.IDLE, unlink)
        if not self.viewers and not self._stop_timer:
            # A moment's grace: a page reload reconnects without restarting the capture.
            self._stop_timer = GLib.timeout_add_seconds(5, self._maybe_stop)
        return False

    def _drop_elements(self, v: Viewer, pad: Gst.Pad):
        if self.tee:
            self.tee.release_request_pad(pad)
        for el in (v.webrtc, v.queue):
            if el is not None and self.pipeline:
                el.set_state(Gst.State.NULL)
                self.pipeline.remove(el)
        v.webrtc = v.queue = v.tee_pad = v.channel = None
        self.departing.pop(v.id, None)
        return False

    # -- control --------------------------------------------------------------

    def on_input(self, viewer_id: str, text: str):
        """A pointer event from a viewer's data channel (asyncio thread). Applied only from the
        controller."""
        v = self.viewers.get(viewer_id)
        if not v or not v.controlling:
            return
        try:
            ev = json.loads(text)
            if ev["t"] == "w":
                self.screen.wheel(int(ev["n"]), float(ev["x"]), float(ev["y"]), self.region)
            elif ev["t"] in ("td", "tm", "tu"):
                f = ev["f"]
                if isinstance(f, int) and not isinstance(f, bool):
                    self.screen.touch(ev["t"][1], f, float(ev["x"]), float(ev["y"]), self.region)
            else:
                self.screen.pointer(ev["t"], float(ev["x"]), float(ev["y"]), self.region)
        except (ValueError, KeyError, TypeError, OverflowError) as exc:
            log.debug("bad input from %s: %s", viewer_id, exc)

    def set_control(self, viewer_id: str, want: bool):
        v = self.viewers.get(viewer_id)
        if not v:
            return
        if want and not (self.args.control and self.screen.can_inject):
            v.send({"type": "control", "active": False,
                    "reason": "control is off on this streamer" if not self.args.control else "XTest is unavailable"})
            return
        was = v.controlling
        if want:
            for other in self.viewers.values():
                if other.controlling and other is not v:
                    other.controlling = False
                    other.send({"type": "control", "active": False, "reason": "another viewer took control"})
            self.screen.release()
            v.controlling = True
            log.info("viewer %s has control", v.id)
        elif v.controlling:
            v.controlling = False
            self.screen.release()
            log.info("viewer %s gave up control", v.id)
        v.send({"type": "control", "active": v.controlling})
        if v.controlling != was:
            self.broadcast_viewers()

    def channel_closed(self, viewer_id: str):
        v = self.viewers.get(viewer_id)
        if not v:
            return
        log.info("viewer %s: its input channel closed", v.id)
        self.media_lost(v.id, True)
        if v.close:
            v.send({"type": "error", "message": "the input channel closed; reconnecting"})
            v.close()

    def media_lost(self, viewer_id: str, revoke: bool):
        v = self.viewers.get(viewer_id)
        if not v or not v.controlling:
            return
        self.screen.release()
        if revoke:
            v.controlling = False
            log.info("viewer %s lost control: its video connection closed", v.id)
            v.send({"type": "control", "active": False, "reason": "the video connection dropped"})
            self.broadcast_viewers()

    def drop_control(self, viewer_id: str):
        v = self.viewers.get(viewer_id)
        if v and v.controlling:
            v.controlling = False
            self.screen.release()

    def status(self) -> dict:
        """What /status reports: the stream, and who is watching (on the asyncio thread)."""
        now = time.monotonic()
        return {
            "version": 1,
            "port": self.args.port,
            "source": "rammpui" if isinstance(self.screen, RammpUILink) else "x",
            "encoder": self.encoder,
            "hardware_encoder": self.encoder == "nvv4l2h264enc",
            "width": self.out_w,
            "height": self.out_h,
            "fps": self.args.fps,
            "streaming": self.pipeline is not None,
            "control_allowed": bool(self.args.control and self.screen.can_inject),
            "key_required": bool(self.args.key),
            "max_viewers": self.args.max_viewers,
            "viewers": [{"id": v.id, "address": v.address, "connected": v.media_up, "controlling": v.controlling,
                         "seconds": int(now - v.joined)} for v in list(self.viewers.values())],
        }

    def broadcast_viewers(self):
        # Coalesced: however many changes come in one turn of the loop (a viewer firing control
        # requests, say), every viewer gets one message with the state after them -- so one viewer
        # cannot fill the others' send queues and get them dropped.
        if self._broadcast_due:
            return
        self._broadcast_due = True

        def go():
            self._broadcast_due = False
            count = len(self.viewers)
            controlled = any(v.controlling for v in self.viewers.values())
            for v in self.viewers.values():
                v.send({"type": "viewers", "count": count, "controlled": controlled})
        self.loop.call_soon_threadsafe(go)


# ── HTTP + WebSocket (standard library only) ────────────────────────────────

KEY_CHARS = frozenset("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-._~")
MAX_MESSAGE = 1 << 20     # bytes in one WebSocket message, however it is fragmented
MAX_FRAGMENTS = 64
MAX_PENDING = 64          # messages waiting to go to one viewer: more, and it is not reading
WRITE_TIMEOUT = 5.0       # seconds one write may wait for a viewer to take it


def is_loopback(address: str) -> bool:
    """Whether a peer address is this device's own (127.x, ::1, or ::ffff:127.x)."""
    try:
        ip = ipaddress.ip_address(address.split("%")[0])
    except ValueError:
        return False
    if isinstance(ip, ipaddress.IPv6Address) and ip.ipv4_mapped:
        ip = ip.ipv4_mapped
    return ip.is_loopback


def hang_up(writer, grace: float | None = None):
    """Close a connection. grace None: at once, dropping anything unsent -- for a peer that stopped
    reading, whose close would otherwise wait on it forever (and its reader with it, so its viewer
    would never be cleaned up). Otherwise: after what is buffered has gone, or after `grace` seconds,
    whichever is first."""
    transport = writer.transport
    if grace is None:
        transport.abort()
        return
    writer.close()
    asyncio.get_running_loop().call_later(grace, transport.abort)


class WebSocket:
    """A server-side WebSocket on an asyncio stream: text frames, ping/pong, close."""

    def __init__(self, reader, writer):
        self.reader, self.writer = reader, writer
        self.closed = False
        self.pending = 0  # sends scheduled and not yet written
        self._lock = asyncio.Lock()

    async def recv(self) -> str | None:
        parts, first_op, total = [], None, 0
        while True:
            try:
                head = await self.reader.readexactly(2)
            except (asyncio.IncompleteReadError, ConnectionError):
                return None
            fin, op = head[0] & 0x80, head[0] & 0x0F
            masked, n = head[1] & 0x80, head[1] & 0x7F
            if n == 126:
                n = struct.unpack("!H", await self.reader.readexactly(2))[0]
            elif n == 127:
                n = struct.unpack("!Q", await self.reader.readexactly(8))[0]
            # A message is bounded as a whole, not per frame: a peer must not grow it without end
            # with non-final continuations.
            if n > MAX_MESSAGE or total + n > MAX_MESSAGE or len(parts) >= MAX_FRAGMENTS:
                return None
            mask = await self.reader.readexactly(4) if masked else b"\0\0\0\0"
            data = bytearray(await self.reader.readexactly(n))
            for i in range(n):
                data[i] ^= mask[i & 3]
            if op == 0x8:  # close
                await self._send(0x8, bytes(data[:2]))
                return None
            if op == 0x9:  # ping
                await self._send(0xA, bytes(data))
                continue
            if op == 0xA:
                continue
            if op != 0x0:
                first_op = op
            parts.append(bytes(data))
            total += n
            if fin:
                if first_op != 0x1:
                    parts, first_op, total = [], None, 0
                    continue
                return b"".join(parts).decode("utf-8", "replace")

    async def send(self, text: str):
        await self._send(0x1, text.encode())

    async def _send(self, op: int, payload: bytes):
        if self.closed:
            return
        n = len(payload)
        head = bytes([0x80 | op]) + (bytes([n]) if n < 126 else
                                     bytes([126]) + struct.pack("!H", n) if n < 1 << 16 else
                                     bytes([127]) + struct.pack("!Q", n))
        async with self._lock:
            if self.closed:
                return
            try:
                self.writer.write(head + payload)
                await asyncio.wait_for(self.writer.drain(), WRITE_TIMEOUT)
            except asyncio.TimeoutError:
                # It stopped reading: drop it, rather than buffer for it without end.
                log.warning("a viewer stopped reading its signalling socket; dropping it")
                self.closed = True
                hang_up(self.writer)
            except (ConnectionError, RuntimeError):
                self.closed = True


class Server:
    def __init__(self, args, streamer: Streamer):
        self.args = args
        self.streamer = streamer

    def _host_ok(self, headers: dict) -> bool:
        """DNS rebinding: a page on evil.example, once that name resolves to the Jetson, sends
        Host and Origin evil.example and both match. So the Host must be a name this machine
        answers to -- an IP address, localhost, its own hostname (or hostname.local), or one given
        with --allow-host -- whatever the Origin says."""
        host = headers.get("host", "")
        name = urlsplit("//" + host).hostname or ""
        if not name:
            return False
        try:
            ipaddress.ip_address(name)
            return True
        except ValueError:
            pass
        me = socket.gethostname().lower()
        trusted = {"localhost", me, me.split(".")[0], me.split(".")[0] + ".local"} | {h.lower() for h in self.args.allow_host}
        if name.lower() in trusted:
            return True
        log.warning("refused a request for host %r (--allow-host to accept that name)", host)
        return False

    def _allowed(self, query: dict) -> bool:
        return not self.args.key or query.get("key", [""])[0] == self.args.key

    def _origin_ok(self, headers: dict) -> bool:
        """A browser's WebSocket says which page opened it (CORS does not cover WebSockets): only this
        server's own viewer page may connect, or an origin given with --allow-origin -- not any page
        that happens to know the Jetson's address and could take control. A client that is not a
        browser sends no Origin."""
        origin = headers.get("origin")
        if origin is None:
            return True
        if origin in self.args.allow_origin:
            return True
        netloc = urlsplit(origin).netloc.lower()
        ok = bool(netloc) and netloc == headers.get("host", "").lower()
        if not ok:
            log.warning("refused a WebSocket from origin %s (host %s)", origin, headers.get("host"))
        return ok

    async def handle(self, reader, writer):
        try:
            request = await asyncio.wait_for(reader.readuntil(b"\r\n\r\n"), 10)
        except (asyncio.TimeoutError, asyncio.IncompleteReadError, asyncio.LimitOverrunError, ConnectionError):
            writer.close()
            return
        lines = request.decode("latin-1").split("\r\n")
        try:
            method, target, _ = lines[0].split(" ", 2)
        except ValueError:
            writer.close()
            return
        headers = {}
        for line in lines[1:]:
            if ":" in line:
                k, v = line.split(":", 1)
                headers[k.strip().lower()] = v.strip()
        url = urlsplit(target)
        query = parse_qs(url.query)
        if not self._host_ok(headers):
            await self._respond(writer, 403, b"unknown host name\n", "text/plain")
            return
        if url.path == "/ws" and headers.get("upgrade", "").lower() == "websocket":
            if not self._allowed(query) or not self._origin_ok(headers):
                await self._respond(writer, 403, b"forbidden\n", "text/plain")
                return
            await self._websocket(reader, writer, headers)
            return
        if method != "GET":
            await self._respond(writer, 405, b"", "text/plain")
            return
        if url.path == "/status":
            # For the app on this device (RammsUI's Settings > Connections), which has no key and
            # needs none: viewers' addresses stay on this device.
            peer = writer.get_extra_info("peername")
            if not is_loopback(peer[0] if peer else ""):
                await self._respond(writer, 403, b"status is only served to this device\n", "text/plain")
                return
            await self._respond(writer, 200, json.dumps(self.streamer.status()).encode(), "application/json")
            return
        if not self._allowed(query):
            await self._respond(writer, 403, b"This stream needs its key: open the address with ?key=...\n", "text/plain")
            return
        name = "index.html" if url.path in ("/", "/index.html") else None
        if name is None:
            await self._respond(writer, 404, b"not found\n", "text/plain")
            return
        await self._respond(writer, 200, (WWW / name).read_bytes(), "text/html; charset=utf-8")

    @staticmethod
    async def _respond(writer, status: int, body: bytes, ctype: str):
        reason = {200: "OK", 403: "Forbidden", 404: "Not Found", 405: "Method Not Allowed"}[status]
        # No framing: another site must not overlay the page invisibly and get its visitors to press
        # Control (clickjacking).
        writer.write(f"HTTP/1.1 {status} {reason}\r\nContent-Type: {ctype}\r\nContent-Length: {len(body)}\r\n"
                     f"Cache-Control: no-store\r\nContent-Security-Policy: frame-ancestors 'none'\r\n"
                     f"X-Frame-Options: DENY\r\nConnection: close\r\n\r\n".encode() + body)
        try:
            await writer.drain()
        finally:
            writer.close()

    async def _websocket(self, reader, writer, headers):
        key = headers.get("sec-websocket-key", "")
        accept = base64.b64encode(hashlib.sha1((key + WS_GUID).encode()).digest()).decode()
        writer.write(("HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
                      f"Sec-WebSocket-Accept: {accept}\r\n\r\n").encode())
        await writer.drain()
        ws = WebSocket(reader, writer)
        loop = asyncio.get_running_loop()
        s = self.streamer
        if len(s.viewers) >= self.args.max_viewers:
            await ws.send(json.dumps({"type": "error", "message": f"the stream is full ({self.args.max_viewers} viewers)"}))
            hang_up(writer, 2)
            return
        vid = secrets.token_hex(4)

        def send(msg: dict):
            # From any thread: the GStreamer callbacks run on its threads. Bounded: a viewer that does
            # not read what it is sent (while it keeps asking for more) is dropped, not buffered for.
            text = json.dumps(msg)

            def schedule():
                if ws.closed:
                    return
                if ws.pending >= MAX_PENDING:
                    log.warning("viewer %s is not reading its signalling socket; dropping it", vid)
                    ws.closed = True
                    hang_up(writer)
                    return
                ws.pending += 1

                async def go():
                    try:
                        await ws.send(text)
                    finally:
                        ws.pending -= 1
                loop.create_task(go())
            loop.call_soon_threadsafe(schedule)

        peer = writer.get_extra_info("peername")
        log.info("viewer %s joined from %s", vid, peer[0] if peer else "?")
        def close():
            # After whatever was sent just before it (an error saying why): those sends are queued on
            # the same loop and take the socket's lock in order, so taking it here waits for them --
            # for at most 2 s.
            async def shut():
                try:
                    await asyncio.wait_for(ws._lock.acquire(), 2)
                    ws._lock.release()
                    flushed = True
                except asyncio.TimeoutError:
                    flushed = False
                ws.closed = True
                hang_up(writer, 2 if flushed else None)
            asyncio.run_coroutine_threadsafe(shut(), loop)

        viewer = Viewer(vid, send, close, address=peer[0] if peer else "")

        def give_up():
            # A page that never answers the offer, or never gets its media connected, would hold a
            # viewer slot (and keep the capture running) for nothing.
            if vid in s.viewers and not viewer.connected:
                log.warning("viewer %s never connected within %g s; dropping it", vid, self.args.connect_timeout)
                send({"type": "error", "message": "The video could not connect. Check this device is on the robot's network, and that the browser allows WebRTC (Vivaldi and Brave can block it)"})
                close()
        timer = loop.call_later(self.args.connect_timeout, give_up)
        hello_w, hello_h = s.planned_size()
        send({"type": "hello", "id": vid, "control_allowed": bool(self.args.control and s.screen.can_inject),
              "width": hello_w, "height": hello_h, "touch": bool(s.screen.touch_input)})
        s.add_viewer(viewer)
        s.broadcast_viewers()
        try:
            while True:
                text = await ws.recv()
                if text is None:
                    break
                try:
                    msg = json.loads(text)
                except ValueError:
                    continue
                kind = msg.get("type")
                if kind == "answer":
                    s.on_answer(vid, msg.get("sdp", ""))
                elif kind == "ice":
                    s.on_ice(vid, msg.get("candidate", ""), int(msg.get("sdpMLineIndex", 0)))
                elif kind == "control":
                    s.set_control(vid, bool(msg.get("want")))
        finally:
            timer.cancel()
            log.info("viewer %s left", vid)
            s.drop_control(vid)
            s.remove_viewer(vid)
            s.broadcast_viewers()
            ws.closed = True
            hang_up(writer, 2)


def main(argv=None):
    p = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    p.add_argument("--source", choices=("rammpui", "x"), default="rammpui",
                   help="rammpui (default): RammpUI's own frames and input, over its local link -- with a window "
                        "or headless (-RenderOffScreen), no X needed; x: capture the X display (ximagesrc) and "
                        "replay input with XTest, for a RammpUI built before the link")
    p.add_argument("--rammpui-port", type=int, default=LINK_DEFAULT_PORT,
                   help=f"RammpUI's stream link, on 127.0.0.1 (default {LINK_DEFAULT_PORT}; RammpUI's -RammpUIStreamPort)")
    p.add_argument("--display", default=os.environ.get("DISPLAY", ":0"),
                   help="--source x: the X display to stream (default $DISPLAY or :0)")
    p.add_argument("--bind", default="0.0.0.0", help="address to listen on (default all)")
    p.add_argument("--port", type=int, default=8080)
    p.add_argument("--fps", type=int, default=30)
    p.add_argument("--bitrate", type=int, default=6000, help="kbit/s (default 6000)")
    p.add_argument("--scale", type=float, default=1.0, help="stream at this fraction of the screen's size (default 1)")
    p.add_argument("--region", help="--source x: stream only x,y,width,height of the screen (default all of it)")
    p.add_argument("--encoder", default="auto", choices=("auto",) + ENCODERS,
                   help="H.264 encoder (default: the Jetson's nvv4l2h264enc, else x264enc, else openh264enc)")
    p.add_argument("--control", action=argparse.BooleanOptionalAction, default=True,
                   help="let a viewer take control (default yes; --no-control: view only)")
    p.add_argument("--key", default=os.environ.get("RAMMPUI_STREAM_KEY", ""),
                   help="require ?key=<this> in the address (default none: anyone on the network)")
    p.add_argument("--max-viewers", type=int, default=4)
    p.add_argument("--connect-timeout", type=float, default=20.0,
                   help="seconds a viewer has to get its video connected before it is dropped (default 20)")
    p.add_argument("--allow-host", action="append", default=[], metavar="NAME",
                   help="also answer to this host name (default: IP addresses, localhost, this machine's "
                        "hostname and hostname.local)")
    p.add_argument("--allow-origin", action="append", default=[], metavar="ORIGIN",
                   help="also accept the signalling WebSocket from this page origin (e.g. https://panel.local); "
                        "by default only this server's own viewer page may connect")
    p.add_argument("--show-pointer", action="store_true", help="--source x: draw the X pointer into the stream")
    p.add_argument("--stun", default="", help="STUN server (stun://host:port); not needed on one network")
    p.add_argument("-v", "--verbose", action="store_true")
    args = p.parse_args(argv)
    if not 0 < args.scale <= 1:
        p.error("--scale must be in (0, 1]")
    if args.source == "rammpui" and (args.region or args.show_pointer):
        p.error("--region and --show-pointer are for --source x: RammpUI's frames are its whole window, with no pointer")
    # The key goes in the address as typed: a "+", "&", "#" or "%" in it would be decoded (or cut
    # off) on the way, and the key that arrived would never match.
    if set(args.key) - KEY_CHARS:
        p.error("--key may only use letters, digits and - . _ ~ (it goes in the page's address as it is)")

    logging.basicConfig(level=logging.DEBUG if args.verbose else logging.INFO,
                        format="%(asctime)s %(levelname)s %(message)s")
    if args.source == "x":
        # ximagesrc (on GStreamer's threads) and XTest (on the asyncio thread) both use Xlib: its
        # threading support must be switched on before any display is opened.
        ctypes.CDLL(ctypes.util.find_library("X11") or "libX11.so.6").XInitThreads()
    Gst.init(None)
    needed = ("ximagesrc" if args.source == "x" else "appsrc", "webrtcbin", "rtph264pay", "h264parse", "nicesrc")
    missing = [e for e in needed if not Gst.ElementFactory.find(e)]
    if missing:
        sys.exit(f"missing GStreamer elements: {', '.join(missing)} -- see doc/jetson.md for the packages")
    screen = XDisplay(args.display) if args.source == "x" else RammpUILink(args.rammpui_port)

    async def run():
        loop = asyncio.get_running_loop()
        streamer = Streamer(args, screen, loop)
        server = Server(args, streamer)
        srv = await asyncio.start_server(server.handle, args.bind, args.port)
        log.info("streaming %s; encoder %s; control %s%s",
                 f"{screen.name} ({screen.width}x{screen.height})" if args.source == "x" else screen.name,
                 streamer.encoder, "available" if args.control and screen.can_inject else "off",
                 "; key required" if args.key else "")
        log.info("open http://<this machine>:%d/%s", args.port, f"?key={args.key}" if args.key else "")
        stop = asyncio.Event()
        for sig in (signal.SIGINT, signal.SIGTERM):
            loop.add_signal_handler(sig, stop.set)
        async with srv:
            await stop.wait()
        screen.close()
        if streamer.pipeline:
            streamer.pipeline.set_state(Gst.State.NULL)
        streamer.glib.quit()

    asyncio.run(run())


if __name__ == "__main__":
    main()
