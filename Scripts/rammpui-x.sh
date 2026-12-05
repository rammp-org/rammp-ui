#!/bin/sh
# rammpui-x.sh -- run RammpUI on the Jetson in a bare X session (no GNOME, no window manager),
# from a terminal or over SSH:
#
#   ./rammpui-x.sh [RammpUI arguments...]        e.g. ./rammpui-x.sh -fullscreen
#
# It starts an X server on its own virtual terminal with only RammpUI in it, rotates the screen
# (right, by default) and maps the touchscreen onto it, turns off screen blanking, and runs the
# package's RammpUI-Arm64.sh (which still sets the Vulkan loader, -RCWebControlEnable and
# -norelativemousemode). Quitting RammpUI (Settings > Quit) ends the X server. Stopping the script
# (Ctrl-C, or SIGINT/SIGTERM from sheppy) asks RammpUI to quit first and lets X close after it.
#
# Without GNOME, touches reach the app directly: no compositor, gestures or on-screen keyboard
# in between. To boot the Jetson to a text console instead of the desktop, and to let X start
# from an SSH session, see doc/jetson.md in rammp-ui (One-time setup).
#
# Scripts/BuildLinuxArm64.ps1 puts this script in every Jetson package, next to RammpUI-Arm64.sh.
#
# Settings, as environment variables:
#   RAMMP_PACKAGE  the unzipped package folder (default: this script's folder when it is in a
#                  package, else the newest ~/RammpUI-*-LinuxArm64)
#   RAMMP_ROTATE   normal | left | right | inverted (default: right, the Jetson's portrait
#                  screen); set it empty (RAMMP_ROTATE=) to leave the rotation as X starts it
#   RAMMP_OUTPUT   the display output to rotate and map the touchscreen to (default: the first
#                  connected one in `xrandr`)
#   RAMMP_TOUCH    part of the touchscreen's name in `xinput list` (default: touch)
#   RAMMP_VT       the virtual terminal X runs on (default: 7)
#   RAMMP_STREAM   set (RAMMP_STREAM=1) to also run rammpui-stream.sh in the session: the UI streamed
#                  to browsers on the same network, http://<jetson>:8080/ (doc/jetson.md:
#                  streaming the UI to other devices); RAMMP_STREAM_ARGS passes it options

if [ "$1" = "--session" ]; then
    # Inside the X session that xinit started.
    shift
    OUTPUT="${RAMMP_OUTPUT:-$(xrandr --query | awk '/ connected/ { print $1; exit }')}"
    if [ -n "$RAMMP_ROTATE" ] && [ -n "$OUTPUT" ]; then
        xrandr --output "$OUTPUT" --rotate "$RAMMP_ROTATE"
    fi
    # Map each touchscreen onto the output; this also turns its touches with the rotation.
    if [ -n "$OUTPUT" ]; then
        xinput list | grep -i "${RAMMP_TOUCH:-touch}" | grep "slave  pointer" |
            sed -n 's/.*id=\([0-9]*\).*/\1/p' | while read -r id; do
                xinput map-to-output "$id" "$OUTPUT" || echo "rammpui-x: could not map input $id to $OUTPUT" >&2
            done
    fi
    # No screen saver or display power-off: nothing else here would wake the screen.
    xset s off s noblank -dpms 2>/dev/null
    # The UI streamer, if asked for; it ends with the X server.
    if [ -n "$RAMMP_STREAM" ]; then
        if [ -x "$RAMMP_PACKAGE/rammpui-stream.sh" ]; then
            # shellcheck disable=SC2086
            "$RAMMP_PACKAGE/rammpui-stream.sh" $RAMMP_STREAM_ARGS &
        else
            echo "rammpui-x: RAMMP_STREAM is set but $RAMMP_PACKAGE has no rammpui-stream.sh" >&2
        fi
    fi
    exec "$RAMMP_PACKAGE/RammpUI-Arm64.sh" "$@"
fi

if [ -z "$RAMMP_PACKAGE" ]; then
    HERE=$(dirname "$(readlink -f "$0")")
    if [ -x "$HERE/RammpUI-Arm64.sh" ]; then
        RAMMP_PACKAGE="$HERE"
    else
        RAMMP_PACKAGE=$(ls -dt "$HOME"/RammpUI-*-LinuxArm64 2>/dev/null | head -n 1)
    fi
fi
RAMMP_ROTATE="${RAMMP_ROTATE-right}"
if [ ! -x "$RAMMP_PACKAGE/RammpUI-Arm64.sh" ]; then
    echo "rammpui-x: no RammpUI-Arm64.sh in '$RAMMP_PACKAGE'; set RAMMP_PACKAGE to the unzipped package" >&2
    exit 1
fi
RAMMP_PACKAGE=$(cd "$RAMMP_PACKAGE" && pwd)
export RAMMP_PACKAGE RAMMP_ROTATE RAMMP_OUTPUT RAMMP_TOUCH RAMMP_STREAM RAMMP_STREAM_ARGS

if pgrep -x Xorg >/dev/null; then
    echo "rammpui-x: an X server is already running (the desktop?). Stop it first: sudo systemctl stop gdm" >&2
    exit 1
fi
# An earlier RammpUI that hasn't finished exiting still holds its ports (30010, 30030, ...).
if pgrep -x RammpUI >/dev/null; then
    echo "rammpui-x: RammpUI is still running (pid $(pgrep -d ' ' -x RammpUI)); wait for it to exit, or kill it" >&2
    exit 1
fi

echo "rammpui-x: starting $RAMMP_PACKAGE on vt${RAMMP_VT:-7}"
SELF=$(readlink -f "$0")
# Signalled itself, xinit hangs up RammpUI and kills X at the same moment; UE then hangs partway
# through its exit and keeps its ports (rammp-ui#106). So xinit runs in its own process group, out
# of reach of a Ctrl-C or sheppy's SIGINT to ours, and stopping sends SIGTERM to RammpUI instead.
# When RammpUI exits, xinit closes X as it does after Settings > Quit.
python3 -c 'import os, sys; os.setpgid(0, 0); os.execvp(sys.argv[1], sys.argv[1:])' \
    xinit "$SELF" --session "$@" -- :0 "vt${RAMMP_VT:-7}" -nolisten tcp -nocursor &
XINIT=$!
stop() {
    trap '' INT TERM HUP
    pkill -TERM -x RammpUI -s 0 || kill -TERM "$XINIT"
    # Give it 10 s, then fall back to stopping xinit (and with it X).
    for _ in 1 2 3 4 5 6 7 8 9 10; do
        kill -0 "$XINIT" 2>/dev/null || exit 0
        sleep 1
    done
    kill -TERM "$XINIT"
    wait "$XINIT"
    exit 1
}
trap stop INT TERM HUP
wait "$XINIT"
