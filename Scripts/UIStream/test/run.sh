#!/bin/bash
# End-to-end test of rammpui_stream.py on any Linux machine, no Jetson needed: a virtual X display
# (Xvfb, portrait like the Jetson's screen) runs testapp.py, a stand-in for RammpUI; the streamer
# serves it with a software encoder; headless Chromium viewers (Playwright) check the picture, take
# control, tap and drag, hand control over, and leave.
#
#   Scripts/UIStream/test/run.sh                       # x264enc
#   ENC=openh264enc EXTRA="--scale 0.5 --key k" URL="http://127.0.0.1:8099/?key=k" EXPW=540 EXPH=960 Scripts/UIStream/test/run.sh
#
# Needs: xvfb, python3-gi + python3-tk, GStreamer (plugins good/bad/ugly, nice), node + playwright.
set -u
HERE=$(dirname "$(readlink -f "$0")"); PY=${PYTHON:-python3}
D=${TEST_DISPLAY:-:99}; T=$(mktemp -d)
Xvfb $D -screen 0 1080x1920x24 -nolisten tcp > $T/xvfb.log 2>&1 & XV=$!
sleep 1.5
DISPLAY=$D $PY "$HERE/testapp.py" 1080 1920 > $T/app.log 2>&1 & APP=$!
sleep 1.5
$PY "$HERE/../rammpui_stream.py" --display $D --port 8099 --encoder ${ENC:-x264enc} --connect-timeout 5 ${EXTRA:-} > $T/stream.log 2>&1 & ST=$!
sleep 2
URL=${URL:-http://127.0.0.1:8099/} APPLOG=$T/app.log STREAMLOG=$T/stream.log NODE_PATH=${NODE_PATH:-$(npm root -g)} \
    timeout 120 node "$HERE/e2e.js"; RC=$?
kill $ST $APP $XV 2>/dev/null; wait 2>/dev/null
[ $RC -eq 0 ] && [ -z "${SHOWLOG:-}" ] || { echo "--- stream log"; tail -${SHOWLOG:-30} $T/stream.log; }
exit $RC
