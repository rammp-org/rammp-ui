"""A headless viewer for rammpui_stream.py, for testing on the device itself (no browser needed):
connects like the viewer page does (signalling WebSocket, WebRTC answer, ICE), counts and decodes the
video it receives, and can take control and send taps, drags and wheel scrolls over the input data
channel.

  viewer.py [--url http://127.0.0.1:8080/] [--seconds 20] [--record out.mp4] [--snapshot out.png]
            [--script "wait 3; control; tap 0.95 0.02; wait 2; snap a.png; drag 0.5 0.8 0.5 0.3; ..."]

Script steps (coordinates are 0..1 of the picture, as the page sends them):
  wait S | control | release | tap X Y | drag X0 Y0 X1 Y1 [SECONDS] | scroll X Y STEPS | snap FILE.png
A scroll's STEPS are wheel notches at X Y: positive scrolls down (the content moves up), negative up.

Prints a JSON summary at the end: frames decoded, size, whether control was granted, and so on.
Needs GStreamer 1.20+ (webrtcbin, nice, an H.264 decoder) and python3-gi, like the streamer.
"""
import argparse
import base64
import json
import os
import socket
import struct
import sys
import threading
import time
from urllib.parse import urlsplit

import gi

gi.require_version("Gst", "1.0")
gi.require_version("GstWebRTC", "1.0")
gi.require_version("GstSdp", "1.0")
from gi.repository import GLib, Gst, GstSdp, GstWebRTC  # noqa: E402

MAX_WHEEL_STEPS = 20  # rammpui_stream.py's limit for one wheel message; bigger scrolls are split


class WS:
    """A minimal client WebSocket (text frames, masked), blocking, with a reader thread that start()
    begins (so the owner can keep a reference to it before any message arrives)."""

    def __init__(self, url, on_message):
        u = urlsplit(url)
        host, port = u.hostname, u.port or 80
        self.sock = socket.create_connection((host, port), timeout=5)
        if ":" in host:
            host = f"[{host}]"  # an IPv6 literal, bracketed in Host and Origin as in the URL
        key = base64.b64encode(os.urandom(16)).decode()
        path = "/ws" + (("?" + u.query) if u.query else "")
        req = (f"GET {path} HTTP/1.1\r\nHost: {host}:{port}\r\nOrigin: http://{host}:{port}\r\n"
               f"Upgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Key: {key}\r\n"
               "Sec-WebSocket-Version: 13\r\n\r\n")
        self.sock.sendall(req.encode())
        head = b""
        while b"\r\n\r\n" not in head:
            chunk = self.sock.recv(4096)
            if not chunk:
                raise RuntimeError("closed during handshake")
            head += chunk
        status = head.split(b"\r\n", 1)[0]
        if b" 101 " not in status:
            raise RuntimeError(f"handshake refused: {status.decode(errors='replace')}")
        self.buf = head.split(b"\r\n\r\n", 1)[1]
        self.sock.settimeout(None)
        self.lock = threading.Lock()
        self.closed = False
        self.on_message = on_message

    def start(self):
        threading.Thread(target=self._read, daemon=True).start()

    def send(self, obj):
        data = json.dumps(obj).encode()
        n = len(data)
        head = bytes([0x81]) + (bytes([0x80 | n]) if n < 126 else
                                bytes([0x80 | 126]) + struct.pack("!H", n) if n < 1 << 16 else
                                bytes([0x80 | 127]) + struct.pack("!Q", n))
        mask = os.urandom(4)
        body = bytes(b ^ mask[i % 4] for i, b in enumerate(data))
        with self.lock:
            if not self.closed:
                self.sock.sendall(head + mask + body)

    def _need(self, n):
        while len(self.buf) < n:
            chunk = self.sock.recv(65536)
            if not chunk:
                raise EOFError
            self.buf += chunk

    def _read(self):
        try:
            while True:
                self._need(2)
                op, n = self.buf[0] & 15, self.buf[1] & 127
                o = 2
                if n == 126:
                    self._need(4)
                    n, o = struct.unpack("!H", self.buf[2:4])[0], 4
                elif n == 127:
                    self._need(10)
                    n, o = struct.unpack("!Q", self.buf[2:10])[0], 10
                self._need(o + n)
                payload, self.buf = self.buf[o:o + n], self.buf[o + n:]
                if op == 1:
                    self.on_message(json.loads(payload))
                elif op == 8:
                    break
        except (EOFError, OSError):
            pass
        self.closed = True
        self.on_message({"type": "_closed"})

    def close(self):
        with self.lock:
            self.closed = True
            try:
                self.sock.close()
            except OSError:
                pass


class Viewer:
    def __init__(self, args):
        self.args = args
        self.events = []  # what the streamer told us
        self.frames = 0
        self.size = None
        self.first_frame_at = None
        self.started = time.monotonic()
        self.control = None
        self.control_granted = False  # ever, not just at the end (a script releases it)
        self.channel = None
        self.last_sample = None
        self.recorder = None  # the media bin, once the video arrives
        self.recorded = threading.Event()  # set when the recording's file has its end (EOS) written
        self.lock = threading.Lock()
        self.pipe = Gst.Pipeline.new("viewer")
        self.webrtc = Gst.ElementFactory.make("webrtcbin", "webrtc")
        self.webrtc.set_property("bundle-policy", GstWebRTC.WebRTCBundlePolicy.MAX_BUNDLE)
        self.pipe.add(self.webrtc)
        # Receive-only H.264, as a browser offers to: without a transceiver of its own, webrtcbin
        # finds none compatible with the offer.
        caps = Gst.Caps.from_string("application/x-rtp,media=video,encoding-name=H264,clock-rate=90000,payload=96")
        self.webrtc.emit("add-transceiver", GstWebRTC.WebRTCRTPTransceiverDirection.RECVONLY, caps)
        self.webrtc.connect("pad-added", self._on_pad)
        bus = self.pipe.get_bus()
        bus.add_signal_watch()
        self.errors = 0
        bus.connect("message::error", self._on_error)
        self.webrtc.connect("on-ice-candidate", lambda _w, m, c: self.ws.send(
            {"type": "ice", "candidate": c, "sdpMLineIndex": m}))
        self.webrtc.connect("on-data-channel", self._on_channel)
        self.pipe.set_state(Gst.State.PLAYING)
        self.ws = WS(args.url, self._on_ws)
        self.ws.start()  # only now: answering an offer sends through self.ws

    def _on_error(self, _bus, msg):
        err, detail = msg.parse_error()
        self.errors += 1
        print("pipeline error:", err.message, detail, flush=True)

    def input_ready(self):
        return self.channel is not None and \
            self.channel.get_property("ready-state") == GstWebRTC.WebRTCDataChannelState.OPEN

    # ── signalling ──
    def _on_ws(self, msg):
        kind = msg.get("type")
        if kind in ("hello", "viewers", "control", "error", "_closed"):
            self.events.append(msg)
        if kind == "control":
            self.control = bool(msg.get("active"))
            self.control_granted = self.control_granted or self.control
        elif kind == "offer":
            GLib.idle_add(self._answer, msg["sdp"])
        elif kind == "ice":
            GLib.idle_add(lambda: self.webrtc.emit("add-ice-candidate", int(msg.get("sdpMLineIndex", 0)),
                                                   msg["candidate"]) and False)

    def _answer(self, sdp):
        _res, sdpmsg = GstSdp.SDPMessage.new_from_text(sdp)
        offer = GstWebRTC.WebRTCSessionDescription.new(GstWebRTC.WebRTCSDPType.OFFER, sdpmsg)

        def on_answer(promise, _data):
            promise.wait()
            reply = promise.get_reply()
            answer = reply.get_value("answer") if reply and reply.has_field("answer") else None
            if answer is None:
                print(f"no answer: {reply.to_string() if reply else 'no reply'}", flush=True)
                return
            self.webrtc.emit("set-local-description", answer, Gst.Promise.new())
            self.ws.send({"type": "answer", "sdp": answer.sdp.as_text()})

        def on_remote_set(promise, _data):
            promise.wait()
            self.webrtc.emit("create-answer", None, Gst.Promise.new_with_change_func(on_answer, None))

        self.webrtc.emit("set-remote-description", offer, Gst.Promise.new_with_change_func(on_remote_set, None))
        return False

    def _on_channel(self, _w, channel):
        self.channel = channel

    # ── media ──
    def _on_pad(self, _w, pad):
        if pad.direction != Gst.PadDirection.SRC:
            return
        print("media pad:", pad.get_current_caps().to_string() if pad.get_current_caps() else pad.get_name(), flush=True)
        # The Jetson's hardware decoder hands out GPU (NVMM) buffers that videoconvert cannot read:
        # nvvidconv copies them out. Elsewhere, whatever software decoder decodebin finds.
        if Gst.ElementFactory.find("nvv4l2decoder") and Gst.ElementFactory.find("nvvidconv"):
            decode = "nvv4l2decoder ! nvvidconv ! video/x-raw,format=RGBA ! videoconvert"
        else:
            decode = "decodebin ! videoconvert"
        # Each branch parses its own copy: the decoders want byte-stream, the recorder AVC.
        desc = ("rtph264depay name=depay ! tee name=t ! queue ! h264parse ! video/x-h264,stream-format=byte-stream,alignment=au ! "
                + decode +
                " ! video/x-raw,format=RGB ! appsink name=sink emit-signals=true max-buffers=1 drop=true sync=false")
        if self.args.record:
            desc += " t. ! queue name=recq ! h264parse ! mp4mux faststart=true ! filesink name=recfile"
        bin_ = Gst.parse_bin_from_description(desc, False)
        if self.args.record:
            # Set as a property, not in the description, where a space in the name would split it.
            recfile = bin_.get_by_name("recfile")
            recfile.set_property("location", self.args.record)
            recfile.get_static_pad("sink").add_probe(Gst.PadProbeType.EVENT_DOWNSTREAM, self._on_record_event)
        sinkpad = Gst.GhostPad.new("sink", bin_.get_by_name("depay").get_static_pad("sink"))
        bin_.add_pad(sinkpad)
        self.pipe.add(bin_)
        result = pad.link(sinkpad)
        if result != Gst.PadLinkReturn.OK:
            print(f"cannot link the media pad: {result}", flush=True)
        bin_.sync_state_with_parent()
        self.recorder = bin_
        bin_.get_by_name("sink").connect("new-sample", self._on_sample)

    def _on_record_event(self, _pad, info):
        if info.get_event().type == Gst.EventType.EOS:
            self.recorded.set()  # mp4mux has written the file's index before passing EOS on
        return Gst.PadProbeReturn.OK

    def finish_recording(self, timeout=5.0):
        """Ends the recording branch alone (the pipeline's own EOS stops at webrtcbin's live
        sources) and waits until the mp4 is finished. True if it was."""
        if self.recorder is None:
            return False
        self.recorder.get_by_name("recq").get_static_pad("sink").send_event(Gst.Event.new_eos())
        return self.recorded.wait(timeout)

    def _on_sample(self, sink):
        sample = sink.emit("pull-sample")
        s = sample.get_caps().get_structure(0)
        with self.lock:
            self.frames += 1
            self.size = (s.get_value("width"), s.get_value("height"))
            self.last_sample = sample
            if self.first_frame_at is None:
                self.first_frame_at = time.monotonic() - self.started
        return Gst.FlowReturn.OK

    def snap(self, path):
        """The last decoded frame as a PNG (what a browser would be showing)."""
        with self.lock:
            sample = self.last_sample
        if sample is None:
            return False
        buf, caps = sample.get_buffer(), sample.get_caps()
        src = Gst.ElementFactory.make("appsrc")
        p = Gst.parse_launch("appsrc name=src ! videoconvert ! pngenc ! filesink name=out")
        p.get_by_name("out").set_property("location", path)
        src = p.get_by_name("src")
        src.set_property("caps", caps)
        src.set_property("format", Gst.Format.TIME)
        p.set_state(Gst.State.PLAYING)
        src.emit("push-buffer", buf)
        src.emit("end-of-stream")
        p.get_bus().timed_pop_filtered(5 * Gst.SECOND, Gst.MessageType.EOS | Gst.MessageType.ERROR)
        p.set_state(Gst.State.NULL)
        return os.path.exists(path)

    # ── input ──
    def send_input(self, t, x, y):
        if self.channel is not None:
            self.channel.emit("send-string", json.dumps({"t": t, "x": round(x, 5), "y": round(y, 5)}))

    def run_script(self, script):
        """Runs the steps; returns the ones that failed (control not granted, a snapshot not saved,
        a step it doesn't know)."""
        failed = []
        for step in [s.strip() for s in script.split(";") if s.strip()]:
            word, *rest = step.split()
            if word == "wait":
                time.sleep(float(rest[0]))
            elif word == "control":
                self.ws.send({"type": "control", "want": True})
                for _ in range(50):
                    if self.control:
                        break
                    time.sleep(0.1)
                if not self.control:
                    failed.append(step)
            elif word == "release":
                time.sleep(0.2)  # input goes over the data channel, this over the WebSocket: let it land first
                self.ws.send({"type": "control", "want": False})
                time.sleep(0.3)
            elif word == "tap":
                x, y = float(rest[0]), float(rest[1])
                self.send_input("d", x, y)
                time.sleep(0.08)
                self.send_input("u", x, y)
            elif word == "drag":
                x0, y0, x1, y1 = map(float, rest[:4])
                dur = float(rest[4]) if len(rest) > 4 else 0.6
                n = max(4, int(dur / 0.03))
                self.send_input("d", x0, y0)
                for i in range(1, n + 1):
                    time.sleep(dur / n)
                    self.send_input("m", x0 + (x1 - x0) * i / n, y0 + (y1 - y0) * i / n)
                self.send_input("u", x1, y1)
            elif word == "scroll":
                x, y, n = float(rest[0]), float(rest[1]), int(rest[2])
                while n and self.channel is not None:
                    k = max(-MAX_WHEEL_STEPS, min(MAX_WHEEL_STEPS, n))  # the streamer's limit per message
                    self.channel.emit("send-string", json.dumps({"t": "w", "n": k, "x": round(x, 5), "y": round(y, 5)}))
                    n -= k
            elif word == "snap":
                ok = self.snap(rest[0])
                print(f"snap {rest[0]}: {ok}", flush=True)
                if not ok:
                    failed.append(step)
            else:
                print(f"unknown step {step!r}", flush=True)
                failed.append(step)
        return failed


def main():
    p = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    p.add_argument("--url", default="http://127.0.0.1:8080/")
    p.add_argument("--seconds", type=float, default=20.0, help="how long to stay connected in all")
    p.add_argument("--record", help="record the received H.264 to this .mp4 (no re-encoding)")
    p.add_argument("--snapshot", help="save the last decoded frame as this .png at the end")
    p.add_argument("--script", default="", help="steps to run once video arrives (see the top of this file)")
    args = p.parse_args()
    Gst.init(None)
    loop = GLib.MainLoop()
    threading.Thread(target=loop.run, daemon=True).start()
    v = Viewer(args)
    deadline = time.monotonic() + args.seconds
    # A script waits for video and for the input channel: control is granted over the WebSocket, and
    # taps sent before the channel opens would be lost.
    while (v.frames == 0 or (args.script and not v.input_ready())) and time.monotonic() < deadline:
        time.sleep(0.1)
    script_ran = bool(v.frames and args.script and v.input_ready())
    failed_steps = []
    if script_ran:
        failed_steps = v.run_script(args.script)
        if failed_steps:
            print(f"steps that failed: {failed_steps}", flush=True)
    elif args.script:
        print("no video or input channel in time: the script did not run", flush=True)
    while time.monotonic() < deadline:
        time.sleep(0.1)
    if args.snapshot:
        v.snap(args.snapshot)
    finalized = bool(args.record) and v.finish_recording()
    v.pipe.set_state(Gst.State.NULL)
    v.ws.close()
    print(json.dumps({"frames": v.frames, "size": v.size, "first_frame_s": v.first_frame_at and round(v.first_frame_at, 2),
                      "control_granted": v.control_granted, "events": [e.get("type") for e in v.events][:12]}))
    # A recording counts only if the pipeline had no error and the mp4 was finished (its index written).
    recorded = not args.record or (finalized and v.errors == 0 and os.path.exists(args.record) and os.path.getsize(args.record) > 0)
    if not recorded:
        print(f"recording failed: {args.record}", flush=True)
    script_ok = not args.script or (script_ran and not failed_steps)
    sys.exit(0 if v.frames and recorded and script_ok else 1)


if __name__ == "__main__":
    main()
