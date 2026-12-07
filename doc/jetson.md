# RammpUI on the Jetson

RammpUI runs on the chair's NVIDIA Jetson AGX Orin (JetPack 6, Ubuntu 22.04),
full screen on its portrait touchscreen. This page covers:
- [installing a package](#installing-a-package) and its one-time setup;
- [running it](#running-it), on the desktop or in a bare X session;
- [streaming the UI](#streaming-the-ui-to-other-devices) to phones, tablets and laptops;
- [the device-specific settings](#what-the-launch-script-does) the package carries;
- [troubleshooting](#troubleshooting).

Packages come from the [releases](https://github.com/rammp-org/rammp-ui/releases) or
from [`Scripts/BuildLinuxArm64.ps1`](building.md#linux-arm64-jetson).

## Installing a package

Copy the zip to the Jetson and unzip it into your home folder:

```bash
scp RammpUI-v0.3.0-Shipping-LinuxArm64.zip jetson:~
ssh jetson
unzip RammpUI-v0.3.0-Shipping-LinuxArm64.zip -d ~/RammpUI-v0.3.0-Shipping-LinuxArm64
```

The release zips keep the scripts and the binary executable. A zip made without Unix
permissions (any zip made on Windows) needs them set again:

```bash
cd ~/RammpUI-v0.3.0-Shipping-LinuxArm64
chmod +x *.sh RammpUI/Binaries/LinuxArm64/RammpUI*
```

### One-time setup

**A newer Vulkan loader.**
- **Why:** UE 5.8 uses the system Vulkan loader only if it is newer than 1.3.204,
  which is what Ubuntu 22.04 ships, and it has no loader of its own for arm64.
  Without a newer one the app stops at an "Unable to initialize Vulkan" box, which on
  the touchscreen looks like a hang.
- **Where the launch script looks:** `~/Vulkan-Loader/build/loader` by default.
  1.4.368 works, and any loader newer than 1.3.204 should. Build it once:

```bash
sudo apt install build-essential cmake python3 libx11-dev libxrandr-dev libwayland-dev
git clone https://github.com/KhronosGroup/Vulkan-Loader.git ~/Vulkan-Loader
cd ~/Vulkan-Loader
cmake -S . -B build -D UPDATE_DEPS=ON -D CMAKE_BUILD_TYPE=Release
cmake --build build -j"$(nproc)"
ls build/loader/libvulkan.so.1          # what the launch script looks for
```

**The UI streamer's packages**, if you will stream the UI (the H.264 encoder comes
with JetPack):

```bash
sudo apt install python3-gi gir1.2-gst-plugins-bad-1.0 gstreamer1.0-plugins-good \
     gstreamer1.0-plugins-bad gstreamer1.0-nice gstreamer1.0-x
```

**A session without the desktop**, recommended for the touchscreen
([below](#in-a-bare-x-session-recommended)):

```bash
# Boot to a text console instead of the desktop:
sudo systemctl set-default multi-user.target
# Let X start from an SSH session, not only from the local console:
ls /usr/lib/xorg/Xorg.wrap || sudo apt install xserver-xorg-legacy
printf 'allowed_users=anybody\nneeds_root_rights=yes\n' | sudo tee /etc/X11/Xwrapper.config
sudo apt install xinit x11-xserver-utils xinput
sudo reboot
```

## Running it

### In a bare X session (recommended)

Touch works much better without GNOME. Touches reach the app directly, with no
compositor, gestures or on-screen keyboard in between. `rammpui-x.sh` starts an X
server on its own virtual terminal with only RammpUI in it. It:
- rotates the screen (right, by default) and maps the touchscreen onto it;
- turns off screen blanking and hides the cursor;
- runs `RammpUI-Arm64.sh`.

From a terminal or over SSH:

```bash
cd ~/RammpUI-v0.3.0-Shipping-LinuxArm64
tmux new -s rammpui ./rammpui-x.sh                   # tmux keeps it running if SSH drops
tmux new -s rammpui env RAMMP_STREAM=1 ./rammpui-x.sh    # ...and stream the UI too
```

- **Arguments** after the script go to RammpUI (for example `./rammpui-x.sh -fullscreen`).
- **Environment variables:**

  | Variable | |
  |---|---|
  | `RAMMP_ROTATE` | `normal`, `left`, `right` (default) or `inverted`. Set it empty to leave the rotation as X starts it. |
  | `RAMMP_TOUCH` | Part of the touchscreen's name in `DISPLAY=:0 xinput list`, if it isn't called "touch". |
  | `RAMMP_OUTPUT` | The display output, when there are several (default: the first connected one in `xrandr`). |
  | `RAMMP_VT` | The virtual terminal X runs on (default 7). |
  | `RAMMP_PACKAGE` | Another package folder (default: the script's own, or the newest `~/RammpUI-*-LinuxArm64`). |
  | `RAMMP_STREAM` | Set it to also run the [UI streamer](#streaming-the-ui-to-other-devices) in the session. `RAMMP_STREAM_ARGS` passes it options. |

- **Stopping:** Settings › Quit, Ctrl-C in its terminal, or `pkill -f RammpUI`. Quitting
  the app ends the session.
- **The desktop again:** `sudo systemctl start gdm` for this boot, or
  `sudo systemctl set-default graphical.target` for good. The script refuses to start
  while the desktop's X server is running.

### On the desktop

```bash
./RammpUI-Arm64.sh
```

GNOME's gestures and compositor sit between the touchscreen and the app, so touch is
less direct. The launch script keeps GNOME's on-screen keyboard shut.

### Connecting the robot

The bridge ([rammp-ui-bridge](https://github.com/rammp-org/rammp-ui-bridge)) usually
runs on the Jetson too, in its Docker container. It connects to Remote Control's
WebSocket on port 30020 and to RMSS on port 30030. Settings › **Connections** shows
whether it is connected. Each row shows its server's state, its clients, and for RMSS
the frames per second.

In a Development build, the `ramms.Connections` console command writes the same rows
to the log (`<package>/RammpUI/Saved/Logs/`), which helps over SSH.

## Streaming the UI to other devices

UE's Pixel Streaming doesn't build for Linux arm64:
- Pixel Streaming 2's WebRTC library (EpicRtc) ships no aarch64 build, and its source
  isn't public;
- neither plugin has a Jetson encoder.

So on the Jetson the UI is streamed from outside the engine, by `rammpui-stream.sh`
(and `UIStream/`) in each package.

- **How it works:** RammpUI reads back each frame it shows and hands it to the
  streamer over a local link (`127.0.0.1:30040`, only while someone watches). The
  streamer encodes it with the Jetson's hardware H.264 encoder (`nvv4l2h264enc`, on the
  VIC and NVENC, not the CPU). Each viewer gets its own WebRTC connection
  (`webrtcbin`), and all of them share one capture and one encode. Because the frames
  come from RammpUI itself, it streams the same with a window or
  [without a screen at all](#streaming-without-a-screen).
- **Viewing:** open `http://<jetson>:8080/` in a browser on a phone, tablet or laptop
  on the same network. The picture fits the window, and ⛶ goes full screen.
- **Control:**
  - **Control** in the page lets that viewer drive the UI. RammpUI applies its input
    through the UI, without moving the real pointer:
    - **On a phone or tablet,** fingers are applied as touches, as the Jetson's own
      touchscreen's are. A tap taps, one finger dragging a list scrolls it, and a drag
      on the 3D view orbits it. Two fingers pinch, and up to five are sent.
    - **With a mouse,** a click clicks and a drag drags. A mouse wheel or a trackpad's
      scroll scrolls; a trackpad's pinch isn't sent.
    - **The `--source x` streamer** (a mouse only, through XTest) gets a finger as the
      mouse. There, a two-finger drag scrolls.
  - One viewer has control at a time. Taking it takes it from whoever had it, and they
    are told.
- **Load:** the capture and encoder run only while someone watches, and stop 5 s
  after the last viewer leaves.
- **On the Jetson's own screen:** Settings › Connections has a **UI stream (browsers)**
  row. It shows whether the streamer is running, the address to open, and each
  browser watching: its address, whether it has control, and for how long. RammpUI
  reads these from the streamer's `/status`, which it serves to the Jetson itself
  only. If the streamer runs on another port, set `ramms.UIStream.Port` to match.

```bash
./rammpui-stream.sh                    # with RammpUI running; or RAMMP_STREAM=1 ./rammpui-x.sh
./rammpui-stream.sh --help
```

| Option | Default | |
|---|---|---|
| `--port` | 8080 | The page and signalling |
| `--fps` | 30 | |
| `--bitrate` | 6000 | kbit/s |
| `--scale` | 1.0 | Stream smaller, for example 0.5 |
| `--no-control` | | View only |
| `--key <k>` | | Viewers must open `http://<jetson>:8080/?key=<k>` |
| `--max-viewers` | 4 | |
| `--source` | `rammpui` | `x` captures the X display instead (`ximagesrc`, input by XTest), for a package built before the link |
| `--rammpui-port` | 30040 | RammpUI's link; RammpUI takes `-RammpUIStreamPort=<port>` (0 turns it off) |
| `--display` | `$DISPLAY`, else `:0` | `--source x` only |

- **Network:** viewers must be on the robot's network. No STUN or TURN is set up, and
  the WebRTC media goes directly between the two over UDP.
- **Browsers:**
  - **Chrome, Edge, Safari and Firefox** work. Plain `http://` is enough, because
    receiving WebRTC doesn't need HTTPS.
  - **Vivaldi and Brave** can block WebRTC's direct UDP in their privacy settings.
    The page then says the video could not connect.
  - **Chrome on Android** may upgrade the address to `https://`. Type the whole
    `http://<jetson>:8080/` address.
  - **On macOS**, a browser needs the *Local Network* permission (System Settings ›
    Privacy & Security). Without it, the page never loads
    (`ERR_ADDRESS_UNREACHABLE`).
- **Security:** anyone on the network who can open the page can watch, and take
  control unless you pass `--no-control`. `--key` keeps out anyone without the key.
- **Off the Jetson:** it falls back to software H.264 (`x264enc`, then `openh264enc`).
  [Extending](extending.md#testing) covers its test bench.

### Streaming without a screen

RammpUI doesn't need a screen or an X server to be streamed. Start it off-screen at
the touchscreen's size, then the streamer:

```bash
./RammpUI-Arm64.sh -RenderOffScreen -ResX=1080 -ResY=1920 &
./rammpui-stream.sh
```

- `-RenderOffScreen` renders with Vulkan and no window, so nothing needs `DISPLAY`.
- The size is what viewers get. Use `-ResX`/`-ResY` for the portrait touchscreen's,
  or any other.
  - Off-screen, UE limits its window to the display its dummy video driver reports
    (1066×600), so `-ResX=1080 -ResY=1920` on its own comes out 1280×720, and
    `-windowed` makes it 888×500.
  - RammpUI applies `-ResX`/`-ResY` itself once its window is up, as `r.SetRes` from
    the console does but with no console needed, so it works in Shipping too. Viewers
    only ever get that size: the streamer gets no frames until it has taken.
  - Until the window has that size (5 s at most), the streamer gets neither a size
    nor frames. It never builds the stream at the interim size, so viewers don't
    reconnect when the real one arrives.
- The streamer waits for RammpUI if it starts first, and reconnects if RammpUI
  restarts.
- One streamer per RammpUI. A second one is refused, and its log says so
  (`RammpUI refused this streamer: RammpUI already has a UI streamer`); stop the
  other, or give each RammpUI its own `-RammpUIStreamPort` and each streamer the
  matching `--rammpui-port`.

## What the launch script does

`Scripts/BuildLinuxArm64.ps1` edits each package's `RammpUI-Arm64.sh`:

- **`-norelativemousemode`.** With relative mouse mode on, SDL3 grabs the window's
  touches on X11 and holds them back: buttons need a long press, and drags (orbiting
  the 3D view) don't arrive. RammsUI also sets `UE_NORELATIVEMOUSEMODE` when it finds
  a touchscreen. UE reads that only once, the first time it switches mouse mode, and
  on the Jetson that wasn't enough. If you start the binary directly, pass the flag
  yourself.
- **The Vulkan loader.** It puts `$RAMMP_VULKAN_LOADER_DIR` (default
  `~/Vulkan-Loader/build/loader`) first on `LD_LIBRARY_PATH`. If that folder has no
  `libvulkan.so.1`, it prints a warning and the system loader is used. The log line
  `Installed Vulkan Loader instance version` says which loader was used.
- **`XMODIFIERS=@im=none`.** GNOME's on-screen keyboard stays shut.
- **`-RCWebControlEnable`.** Remote Control's web servers start (RammpUI's startup
  module adds it too).

### Frame rate and scalability

`Config/LinuxArm64/LinuxArm64GameUserSettings.ini`:
- **Frame cap:** 30 fps. A cap keeps a share of the Orin for the robot's other
  processes; at 30 the UI's GPU work (~25 ms a frame) still fits.
- **Medium (`1`):** global illumination, shadows, reflections, post-process and
  anti-aliasing. At reflections `1`, Lumen reflections are off and screen-space
  reflections are used. The other groups stay at Epic.
- **Low (`0`)** is there if the Orin needs more headroom.

- **The cap has to be `FrameRateLimit` in that file.** At startup GameUserSettings
  applies `FrameRateLimit` over any `t.MaxFPS` in an Engine ini, and its default, `0`,
  means uncapped.
- **They are defaults.** The device's own `GameUserSettings.ini` overrides them, so a
  device that ran an older build keeps its old values:
  - **Development:** `<package>/RammpUI/Saved/Config/LinuxArm64/GameUserSettings.ini`.
    Replacing the package folder resets it.
  - **Shipping:** `~/.config/Epic/RammpUI/Saved/Config/LinuxArm64/GameUserSettings.ini`.
    It survives redeploys.

  To reset them, **stop the app first** (it rewrites the file when it exits). Then
  delete the `FrameRateLimit` and `sg.` lines, or the whole file, and start the app.
  The operator's settings (Settings panel) are in the same file, so deleting it resets
  those too.
- **To check what is live** in a Development build:

  ```bash
  ./RammpUI-Arm64.sh -ExecCmds="t.MaxFPS,sg.GlobalIlluminationQuality,sg.ShadowQuality"
  ```

  That writes each value, and what set it, to the log.

## Troubleshooting

| Symptom | Cause |
|---|---|
| Black screen or a hang at start; "Unable to initialize Vulkan" | No newer Vulkan loader ([setup](#one-time-setup)), or `RAMMP_VULKAN_LOADER_DIR` points at the wrong place |
| Crash at the first frame in the RHI thread | An engine ini overriding `r.Vulkan.AllowDynamicRendering=0` (`Config/LinuxArm64/LinuxArm64Engine.ini`). The Orin's driver lacks `VK_KHR_dynamic_rendering_local_read`. |
| Taps need a long press; drags don't orbit | The binary was started without `-norelativemousemode` |
| `Permission denied` running a script | The zip lost its Unix permissions ([chmod](#installing-a-package)) |
| `rammpui-x: an X server is already running` | The desktop is up: `sudo systemctl stop gdm`, or boot to the console ([setup](#one-time-setup)) |
| `rammpui-x: no RammpUI-Arm64.sh in ...` | Run it from the unzipped package, or set `RAMMP_PACKAGE` |
| X won't start over SSH | `/etc/X11/Xwrapper.config` isn't set up ([setup](#one-time-setup)) |
| The bridge can't connect to Remote Control | The app isn't running, or was started with `-RCWebControlDisable`. Remote Control **HTTP** (30010) listens on `localhost` only by default, so from another machine use the WebSocket (30020), or set `[HTTPServer.Listeners] DefaultBindAddress` in the engine config |
| The page loads but the video doesn't connect | The browser blocks WebRTC UDP (Vivaldi, Brave), or the viewer isn't on the same network |
| Settings › Connections says the UI stream is off | The streamer isn't running, or runs on another port (`ramms.UIStream.Port`) |
