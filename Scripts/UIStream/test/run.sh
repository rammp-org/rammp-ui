#!/bin/bash
# End-to-end test of rammpui_stream.py on any Linux machine, no Jetson needed: a stand-in for RammpUI
# runs, the streamer serves it with a software encoder, and headless Chromium viewers (Playwright)
# check the picture, take control, tap and drag, hand control over, and leave. Either source:
#   SOURCE=x (default)  a virtual X display (Xvfb, portrait like the Jetson's screen) runs testapp.py,
#                       captured with ximagesrc and driven with XTest (--source x)
#   SOURCE=rammpui      fakeui.py serves RammpUI's stream link (--source rammpui): no X at all
#
#   Scripts/UIStream/test/run.sh                       # x264enc
#   SOURCE=rammpui Scripts/UIStream/test/run.sh
#   SOURCE=rammpui FAKEUI_ARGS=--no-touch Scripts/UIStream/test/run.sh   # an older RammpUI, without touches
#   ENC=openh264enc EXTRA="--scale 0.5 --key k" URL="http://127.0.0.1:8099/?key=k" EXPW=540 EXPH=960 Scripts/UIStream/test/run.sh
#
# Needs: xvfb and python3-tk (SOURCE=x), python3-gi, GStreamer (plugins good/bad/ugly, nice), node +
# playwright.
set -u
HERE=$(dirname "$(readlink -f "$0")"); PY=${PYTHON:-python3}
# Unit checks first (no display, encoder or browser needed).
$PY "$HERE/unit.py" || exit 1
T=$(mktemp -d)
if [ "${SOURCE:-x}" = rammpui ]; then
    # RammpUI's link on a port of its own, not 30040: a real RammpUI may be running here.
    LINKPORT=${LINKPORT:-30140}
    $PY "$HERE/fakeui.py" --port $LINKPORT ${FAKEUI_ARGS:-} 1080 1920 > $T/app.log 2>&1 & APP=$!; XV=
    for _ in $(seq 50); do grep -q ready $T/app.log && break; kill -0 $APP 2>/dev/null || break; sleep 0.1; done
    grep -q ready $T/app.log || { echo "fakeui.py did not start"; cat $T/app.log; kill $APP 2>/dev/null; exit 2; }
    SRC="--source rammpui --rammpui-port $LINKPORT"
else
# A display of its own, so the test's taps can never land in someone's real session: Xvfb picks a
# free number (or TEST_DISPLAY, refused if something already has it).
if [ -n "${TEST_DISPLAY:-}" ]; then
    D=$TEST_DISPLAY; N=${D#:}; N=${N%%.*}  # :1.0 -> 1
    [ -e "/tmp/.X11-unix/X$N" ] && { echo "display $D is already in use"; exit 2; }
    Xvfb :$N -screen 0 1080x1920x24 -nolisten tcp > $T/xvfb.log 2>&1 & XV=$!
    # Nothing connects until this Xvfb is up: otherwise the app and streamer could reach another
    # X server on that display.
    for _ in $(seq 50); do [ -e "/tmp/.X11-unix/X$N" ] && break; kill -0 $XV 2>/dev/null || break; sleep 0.1; done
    if ! kill -0 $XV 2>/dev/null || [ ! -e "/tmp/.X11-unix/X$N" ]; then echo "Xvfb did not start"; cat $T/xvfb.log; exit 2; fi
    D=:$N
else
    Xvfb -displayfd 3 -screen 0 1080x1920x24 -nolisten tcp 3> $T/display > $T/xvfb.log 2>&1 & XV=$!
    for _ in $(seq 50); do [ -s $T/display ] && break; sleep 0.1; done
    [ -s $T/display ] || { echo "Xvfb did not start"; cat $T/xvfb.log; exit 2; }
    D=:$(tr -d '[:space:]' < $T/display)
fi
sleep 1.5
DISPLAY=$D $PY "$HERE/testapp.py" 1080 1920 > $T/app.log 2>&1 & APP=$!
sleep 1.5
SRC="--source x --display $D"
fi
$PY "$HERE/../rammpui_stream.py" $SRC --port 8099 --encoder ${ENC:-x264enc} --connect-timeout 5 ${EXTRA:-} > $T/stream.log 2>&1 & ST=$!
# Only once this streamer is serving: if it could not take the port (another streamer has it), the
# browsers would be testing -- and tapping on -- that one instead.
for _ in $(seq 100); do grep -q "open http://" $T/stream.log && break; kill -0 $ST 2>/dev/null || break; sleep 0.1; done
if ! grep -q "open http://" $T/stream.log || ! kill -0 $ST 2>/dev/null; then
    echo "the streamer did not start:"; tail -20 $T/stream.log
    kill $ST $APP $XV 2>/dev/null; wait 2>/dev/null; exit 2
fi
URL=${URL:-http://127.0.0.1:8099/} APPLOG=$T/app.log STREAMLOG=$T/stream.log NODE_PATH=${NODE_PATH:-$(npm root -g)} \
    timeout 120 node "$HERE/e2e.js"; RC=$?
kill $ST $APP $XV 2>/dev/null; wait 2>/dev/null
[ $RC -eq 0 ] && [ -z "${SHOWLOG:-}" ] || { echo "--- stream log"; tail -${SHOWLOG:-30} $T/stream.log; }
exit $RC
