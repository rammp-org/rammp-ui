#!/bin/sh
# rammpui-stream.sh -- stream RammpUI's screen to browsers on the same network, with optional touch
# control, from the Jetson (UE's Pixel Streaming does not build for Linux arm64):
#
#   ./rammpui-stream.sh [options]        then open http://<jetson>:8080/ on a phone, tablet or laptop
#
# It takes RammpUI's own frames over RammpUI's local link (127.0.0.1:30040) -- with a window, or
# headless (-RenderOffScreen, no X server) -- encodes them with the Jetson's hardware H.264 encoder
# and sends them to each viewer over WebRTC. A viewer can switch on Control in the page to drive the
# UI with taps and drags, which RammpUI applies itself (one viewer at a time; --no-control for view
# only). The capture and encoder run only while someone watches. --source x captures the X display
# instead, for a package built before the link.
#
# Options (./rammpui-stream.sh --help for all): --port (8080), --fps (30), --bitrate in kbit/s
# (6000), --scale (1.0), --no-control, --key (viewers then open http://<jetson>:8080/?key=<key>),
# --max-viewers (4).
#
# With rammpui-x.sh, RAMMP_STREAM=1 starts it inside the bare X session, and RAMMP_STREAM_ARGS
# passes it options: RAMMP_STREAM=1 RAMMP_STREAM_ARGS="--no-control" ./rammpui-x.sh
#
# Needs, once (the encoder, nvv4l2h264enc, comes with JetPack):
#   sudo apt install python3-gi gir1.2-gst-plugins-bad-1.0 gstreamer1.0-plugins-good \
#        gstreamer1.0-plugins-bad gstreamer1.0-nice gstreamer1.0-x
# Scripts/BuildLinuxArm64.ps1 puts this script, and UIStream/ beside it, in every Jetson package.

HERE=$(dirname "$(readlink -f "$0")")
# DISPLAY / XAUTHORITY: only --source x uses them.
export DISPLAY="${DISPLAY:-:0}"
# The desktop's X server wants its cookie; the bare X session (rammpui-x.sh) has none.
if [ -z "$XAUTHORITY" ]; then
    for f in "/run/user/$(id -u)/gdm/Xauthority" "$HOME/.Xauthority"; do
        if [ -r "$f" ]; then export XAUTHORITY="$f"; break; fi
    done
fi
exec "${PYTHON:-python3}" "$HERE/UIStream/rammpui_stream.py" "$@"
