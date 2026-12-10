<h1 align="center">RammpUI</h1>

<p align="center">
  <b>The operator's touchscreen for the RAMMP robot</b><br>
  An Unreal Engine 5.8 interface for a powered wheelchair with a Kinova Gen3 arm. It
  shows what the robot sees and what it found, and asks the person in the chair what
  to do. It runs on the chair's Jetson AGX Orin, and on Windows.
</p>

<p align="center">
  <img alt="Unreal Engine 5.8" src="https://img.shields.io/badge/Unreal%20Engine-5.8-0E1128?logo=unrealengine&logoColor=white">
  <img alt="Platforms" src="https://img.shields.io/badge/runs%20on-Jetson%20AGX%20Orin%20%7C%20Windows-76b900">
  <img alt="Interfaces" src="https://img.shields.io/badge/talks-Remote%20Control%20%7C%20RMSS%20%7C%20WebRTC-4c8eda">
  <a href="https://github.com/rammp-org/rammp-ui/releases/latest"><img alt="Release" src="https://img.shields.io/github/v/release/rammp-org/rammp-ui"></a>
  <a href="LICENSE"><img alt="MIT license" src="https://img.shields.io/badge/license-MIT-2ea44f"></a>
</p>

<p align="center">
  <img src="doc/images/readme/hero.webp" width="100%" alt="Four RammpUI screens from the Jetson: the 3D view with the scene camera's depth and the objects the robot found, the camera overlay with the fridge, table and microwave boxed, the six fisheye cameras projected around the chair, and a task in progress in the engine panel">
</p>

<p align="center">
  <a href="#highlights">Highlights</a> ·
  <a href="#whats-inside">What's inside</a> ·
  <a href="#quick-start">Quick start</a> ·
  <a href="#documentation">Documentation</a> ·
  <a href="#plugins">Plugins</a> ·
  <a href="#related-repositories">Related repositories</a>
</p>

## Highlights

<table>
  <tr>
    <td width="33%" valign="top">
      <img src="doc/images/readme/fisheyes.webp" width="100%" alt="The chair's six fisheye cameras projected onto a bowl and then a plane around the robot model, as the view slowly orbits"><br>
      <b>Every camera, all around the chair.</b> Any camera the robot streams
      with its intrinsics, lens and pose is projected into the 3D scene, as
      many as it sends. Here the chair's six fisheyes blend into one view on a
      bowl, then a floor. The scene camera, with its depth, joins them the
      same way, and so would any other.
    </td>
    <td width="33%" valign="top">
      <img src="doc/images/readme/depth3d.webp" width="100%" alt="The scene camera's depth as a live 3D surface in front of the chair, then as a point cloud, with the detected fridge, table, microwave and food containers labelled, as the view slowly orbits"><br>
      <b>3D from the depth camera.</b> The scene camera's depth becomes a live
      surface in front of the chair (Projective Grid Mapping on the GPU) or a
      point cloud, with the detected objects labelled where they are. Objects
      off screen stay as POIs at its edge, with how long ago they were seen.
    </td>
    <td width="33%" valign="top">
      <img src="doc/images/readme/detections.webp" width="100%" alt="The camera overlay showing the scene camera with the fridge, table and microwave boxed, then the 3D view tilting to show the same objects as labels over the depth surface"><br>
      <b>What the robot sees, and what it found.</b> The camera overlay shows
      the robot's view or the scene camera, with each detected object boxed;
      the same objects are labelled in 3D, and the selected one is picked out
      everywhere.
    </td>
  </tr>
  <tr>
    <td width="33%" valign="top">
      <img src="doc/images/readme/panel.webp" width="100%" alt="The engine panel asking what to do with fridge_1, with Open, Close and Deselect buttons, over the 3D view"><br>
      <b>The robot asks; the operator answers.</b> The robot's engines put
      questions, choices and progress in one panel built from JSON, and get back
      each tap and button press.
    </td>
    <td width="33%" valign="top">
      <img src="doc/images/readme/remote.webp" width="100%" alt="A remote viewer driving the Jetson's UI over the UI stream: opening Settings and changing the projection"><br>
      <b>Watch and drive it from any browser.</b> The Jetson streams its screen
      over WebRTC, using its hardware encoder, to phones, tablets and laptops on
      the network. One viewer at a time can tap, drag and scroll.
    </td>
    <td width="33%" valign="top">
      <img src="doc/images/readme/connections.webp" width="100%" alt="Settings › Connections: the device's addresses, Remote Control, the RMSS camera stream at 60 frames per second, and the UI stream with a viewer in control"><br>
      <b>See what's connected.</b> The device's addresses, and live state for
      Remote Control, the camera stream and each browser watching. Useful when
      the chair is set up in a new place.
    </td>
  </tr>
</table>

<sub>Screens recorded from RammpUI v0.3.0 (Shipping) on the Jetson. The robot's
recordings were played into it: the fisheyes through rammp-ui-bridge, the scene camera
and detections with `ramms-bag`. Settings (projection, depth limits, point cloud
style, detections, zoom without a pinch, interface size) appear in the browser clip.</sub>

### In progress: the scene, built from depth

<table>
  <tr>
    <td width="33%" valign="top">
      <img src="doc/images/readme/depthsheet.webp" width="100%" alt="The depth sheet on the Jetson: the scene camera's depth as a mesh painted with its image, and the near fridge and table fitted with grey boxes, as the view slowly turns behind the chair">
    </td>
    <td valign="top">
      <b>The depth sheet,</b> by <a href="https://github.com/RyanLaleyGames">Ryan Laley</a>,
      is the first step towards a lasting 3D model of what is around the chair. A few
      times a second it turns the depth camera's newest frame into a triangle mesh,
      painted with the camera's image, and drops the triangles that span a jump in
      depth. Near objects are fitted with upright boxes, followed from frame to frame
      and kept for a while when something hides them, and the background is
      remembered behind them. It is a prototype and off by default: turn it on with
      <code>Ramms.DepthSheet 1</code> in a Development build's console (or
      <code>-ExecCmds="Ramms.DepthSheet 1"</code>). Settings › <i>Camera image on the 3D
      scene</i> paints it or leaves it plain. Next is fusing frames into a volume (TSDF).
      <br><br>
      <sub>Recorded from a Development build on the Jetson, with the same recording
      played in.</sub>
    </td>
  </tr>
</table>

## What's inside

**For the operator**
- **A 3D view** of the robot model, posed by the arm's joint states. Every camera
  the robot streams (any number, each with its intrinsics, lens and pose) is
  projected around it, in four ways: 3D depth, point cloud, ellipsoid or plane. Orbit
  with a drag; zoom with a pinch, a double-tap-and-drag or the zoom button. The orbit
  point can sit ahead of the chair, where the arm works.
- **Detected objects** as 3D boxes and labels, as boxes on camera images, and as POIs.
  Tap one to select it, or tap empty space to deselect. Boxes fade as their object
  goes unseen.
- **A camera overlay** that shows the robot's view or the scene camera, filled or fit.
  The robot opens it when it has something to show.
- **The engine panel:** the active task's question, buttons and progress, with long
  titles and messages handled.
- **Settings:** projection, depth, detections, selection, zoom, interface size and
  Connections. Also Reset, and Quit for a device with no desktop.

**For the robot**
- **Remote Control** (HTTP 30010, WebSocket 30020): the `RCP_RammsBridge` preset's
  functions (`UpdatePanel`, `UpdateDetectedObjects`, `UpdateGuidanceZones`,
  `OpenCameraFeed`, `CloseCameraFeed`, `PollUIEvents`), with UI events coming back, and the robot
  model's joint targets. A package allows only the functions listed in
  `Config/DefaultRemoteControl.ini`.
- **RMSS** (TCP 30030): camera frames as raw, LZ4, JPEG or PNG. Each frame carries
  its intrinsics, lens model and pose, so a new camera shows up without changes to
  the app.

**On the Jetson**
- **Packages for Linux arm64,** cross-compiled from Windows. They are tuned for the
  AGX Orin: a newer Vulkan loader, a 30 fps cap, Medium scalability and touch fixes.
- **A bare X session** (`rammpui-x.sh`) with only the app in it, rotated for the
  portrait touchscreen.
- **The UI stream** (`rammpui-stream.sh`): the screen over WebRTC to browsers on the
  network, with touch, mouse and scroll control. Pixel Streaming doesn't build for
  arm64.

**For development**
- **Replay** a recording from the robot into the app with
  [ramms-tools](https://github.com/rammp-org/ramms-tools)' `ramms-bag`. Neither the
  robot nor ROS is needed.
- **Push test panels and objects** with `ramms-ui-bridge-test`. Console commands drive
  taps and drags in Development builds.
- **Test the UI streamer** on any Linux machine, and with a headless viewer on the
  Jetson.

## Quick start

**On the Jetson**, from a [release](https://github.com/rammp-org/rammp-ui/releases/latest):

```bash
unzip RammpUI-v0.3.0-Shipping-LinuxArm64.zip -d ~/RammpUI-v0.3.0-Shipping-LinuxArm64
cd ~/RammpUI-v0.3.0-Shipping-LinuxArm64
./RammpUI-Arm64.sh                       # on the desktop
RAMMP_STREAM=1 ./rammpui-x.sh            # or: full screen without the desktop, streamed to http://<jetson>:8080/
```

The Jetson needs a newer Vulkan loader, built once, and a little setup for the bare
session. [Jetson](doc/jetson.md) has the steps.

**From source**, with Unreal Engine 5.8, Visual Studio 2022 or 2026 and CMake:

```bash
git clone --recurse-submodules git@github.com:rammp-org/rammp-ui.git
```

Build the one library Unreal doesn't build itself, RammsRtps' RTPS library:
`.\Plugins\RammsRtps\ThirdParty\build.ps1` (`build.sh` on macOS; see
[Building](doc/building.md#the-rtps-library)). Then open `RammpUI.uproject`, let it
build, and press **Play** on `Map_UI`. To see it with real data:

```bash
pip install 'ramms-tools[bag] @ git+https://github.com/rammp-org/ramms-tools.git'
ramms-bag play path/to/bag
```

[Building](doc/building.md) covers command-line builds, packaging for Windows and the
Jetson, and releases.

## Documentation

| Guide | What's in it |
|---|---|
| [How it works](doc/how_it_works.md) | The pieces and how they connect: the bridge, Remote Control and RMSS, what's in `Map_UI` and the HUD, how the 3D view is drawn, startup |
| [Building and packaging](doc/building.md) | Prerequisites, cloning, building in the editor and from the command line, packaging for Windows and the Jetson, the build's version, making a release |
| [Jetson](doc/jetson.md) | Installing a package, the Vulkan loader, the bare X session, streaming the UI to browsers, the device's frame cap and scalability, troubleshooting |
| [Replaying robot recordings](doc/replaying_recordings.md) | `ramms-bag` and `ramms-ui-bridge-test`: working on the UI with real data at a desk, or on the Jetson |
| [Extending](doc/extending.md) | Where code belongs, changing a plugin, adding settings, robot functions and cameras, reacting to the UI, testing, style |

The guides are also published, with search, on the RAMMP docs site at
<https://rammp-org.github.io/rammp-ui/>.

The plugins document themselves in depth. [RammsUI's README](https://github.com/rammp-org/ramms-ui#readme)
covers every widget, setting and projection; its
[Development guide](https://github.com/rammp-org/ramms-ui/blob/main/DEVELOPMENT.md)
covers writing widgets.

## Plugins

Most of RammpUI is in plugins, each a git submodule with its own repository:

| Plugin | What it does | Docs |
|---|---|---|
| **RammsUI** | The HUD, widgets, settings and Connections, the camera overlay, camera projection (decals, PGM depth, point clouds), detection markers, the bridge's receiver, the event bus and themes | [README](https://github.com/rammp-org/ramms-ui#readme) |
| **RammsStreaming** | The RMSS binary protocol over TCP (port 30030): the stream server, sinks and sources, compression and metadata | [README](https://github.com/rammp-org/ramms-streaming#readme) |
| **RammsCore** | Robot components: skeletal pose and kinematic chains, the Kinova Gen3 arm, the wheelchair and gripper | [README](https://github.com/rammp-org/ramms-core#readme) |
| **RammsControl** | The control-surface model: how a robot describes its controls and how any input drives them | [README](https://github.com/rammp-org/ramms-control#readme) |
| **RammsAssets** | Meshes and materials: the RAMMP Gen 1 chair, the Gen3 arm, the gripper and cameras | [README](https://github.com/rammp-org/ramms-assets#readme) |
| **CameraCapture** | Calibrated scene capture: intrinsics, RGB, depth and motion vectors | [README](https://github.com/finger563/unreal-camera-capture#readme) |
| **RammsRtps** | Joins the robots' RTPS (DDS) network: a participant and components to publish, subscribe, serve and call, with the RAMMP message types. RammpUI doesn't join yet | [README](https://github.com/rammp-org/ramms-rtps#readme) |

## Related repositories

- **[rammp-ui-bridge](https://github.com/rammp-org/rammp-ui-bridge):** the ROS 2 nodes
  on the robot that drive this UI. They turn the Orchestrator's state into panels and
  objects, and forward the cameras over RMSS.
- **[ramms-tools](https://github.com/rammp-org/ramms-tools):** Python tools and the
  RMSS client. `ramms-bag` replays recordings and `ramms-ui-bridge-test` exercises the
  bridge's interface.
- **[ramms-sim](https://github.com/rammp-org/ramms-sim):** the RAMMS simulator of the
  same robot, which shares these plugins.

## License

MIT. See [LICENSE](LICENSE).
