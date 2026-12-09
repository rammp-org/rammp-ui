# Extending RammpUI

How to add to RammpUI: where code belongs, how a change to a plugin reaches the app,
recipes for common changes, and how to test them. Read [How it works](how_it_works.md)
first.

## Where things go

Most of RammpUI is in its plugins, and the plugins are shared. RammsUI, for example,
is also the UI of the [RAMMS simulator](https://github.com/rammp-org/ramms-sim) and of
other projects. So:

| Change | Goes in |
|---|---|
| The HUD, widgets, settings, the camera overlay, projections, detection markers, the bridge's receiver and subsystem | **RammsUI** ([ramms-ui](https://github.com/rammp-org/ramms-ui)) |
| The RMSS protocol, the stream server and sink | **RammsStreaming** ([ramms-streaming](https://github.com/rammp-org/ramms-streaming)) |
| The robot model's pose, kinematic chains, arm and wheelchair components | **RammsCore** ([ramms-core](https://github.com/rammp-org/ramms-core)), with meshes in **RammsAssets** |
| How a robot describes its controls | **RammsControl** ([ramms-control](https://github.com/rammp-org/ramms-control)) |
| What only this app needs: `Map_UI` and its Blueprints, the orbit camera, the startup flags, the version, the Jetson packaging and scripts, the UI streamer | **This repository** |

### This repository

```
rammp-ui/
├── RammpUI.uproject
├── Config/                     Project settings
│   ├── DefaultRemoteControl.ini    The functions a package lets Remote Control call
│   └── LinuxArm64/             The Jetson's frame cap, scalability and Vulkan settings
├── Content/
│   ├── Maps/Map_UI             The level the app runs
│   ├── Blueprints/             BP_MobileDisplayActor and its child actors, the robot display
│   ├── OrbitCamera/            The 3D view's camera (OrbitBlueprint) and touch handling
│   └── UI/                     The project's own widgets and icons (the HUD is RammsUI's)
├── Source/
│   ├── RammpUI/                Game module: the version, zoom and orbit-point adapters
│   └── RammpUIStartup/         Turns Remote Control's web servers on outside the editor
├── Plugins/                    Submodules (see the table above)
├── Scripts/
│   ├── BuildWindowsX86_64.ps1, BuildLinuxArm64.ps1, WriteVersionStamp.ps1
│   ├── rammpui-x.sh            The Jetson's bare X session
│   ├── rammpui-stream.sh, UIStream/    The UI streamer, its page and its tests
│   └── set_status.py, send_notification.py    Older scripts for the StatusPanel widget
└── doc/                        These guides
```

`set_status.py` and `send_notification.py` predate the current HUD. They call
`URammsRemoteBridge` directly, which a package refuses (it isn't in
`DefaultRemoteControl.ini`), and target the `StatusPanel` widget, which `W_RAMMS_UI`
doesn't use.

A feature in a shared plugin must leave the plugin's other users working. Make it a
setting, an option on a component, or an interface a project implements. Don't change
what everyone gets. The project's own C++ shows the pattern: it adapts the project's
Blueprint cameras to RammsUI's interfaces, rather than RammsUI knowing about them
([below](#adapting-the-projects-blueprints-from-c)).

### Platforms

- **Linux arm64 (the Jetson) is the target that matters.** Every feature must work
  there.
- **Keep Android and iOS possible.** That means:
  - no Windows-only APIs;
  - no Python at runtime (the editor's Python is for tools only);
  - no editor-only modules in runtime code;
  - nothing that needs a desktop shell.
- **The UI is portrait-first,** for the touchscreen. Landscape should still be usable,
  but isn't the priority.
- **Assume touch.** A finger is less precise than a mouse, has no hover and can't
  right-click, and many operators can't pinch. RammsUI gives every pinch an
  alternative (double-tap-and-drag, the zoom button).

## Changing a plugin

The plugins are git submodules pinned to a commit. A plugin change is two pull
requests:

1. **In the plugin's repository:** branch, change, test in RammpUI (the submodule is a
   normal checkout, so work in `Plugins/RammsUI` directly), push, open a PR, merge.
2. **In this repository:** point the submodule at the merged commit:

   ```bash
   cd Plugins/RammsUI && git fetch && git checkout origin/main && cd ../..
   git add Plugins/RammsUI
   git commit -m "Point Plugins/RammsUI at ramms-ui main: <what changed> (ramms-ui #NN)"
   ```

   Open a PR for that. Keep the pointer on the plugin's `main`, not on a feature
   branch.

Close the editor before switching branches or pulling. It holds the plugins' binaries
and assets open, and a checkout that changes an open `.uasset` fails or leaves the
editor with stale content.

## Recipes

### Adding an operator setting

Settings live in RammsUI. They are kept per user in `GameUserSettings.ini` and shown
in the settings panel.

1. **The value:** a property on `URammsUserSettings`.
2. **Applying it:** a setter and an `Apply` step on `URammsSettingsSubsystem`. Leave a
   setting at its default alone, so a level's own values stand until the operator
   changes it.
3. **The control:** a row in `URammsSettingsPanel::BuildContent`, with
   `URammsSettingsSwitch`, `URammsSettingsSegmented` or `URammsSettingsSlider`.
4. **Blueprints can read it:** the subsystem mirrors each value into the property store
   as `Settings.<Name>`, and `OnSettingsChanged` fires with its name.

[RammsUI's README](https://github.com/rammp-org/ramms-ui#settings-panel--rammssettingssubsystem)
lists every setting and how each is applied.

### Exposing a new function to the robot

The robot reaches the app only through Remote Control, and a package refuses any
function it doesn't allow. A new call needs all four of these:

1. **The function:** a `UFUNCTION(BlueprintCallable)` on `ARammsBridgeReceiver`
   (RammsUI) that hands the call to `URammsBridgeSubsystem`. The bridge sends
   parameters by name, so the names are part of the interface.
2. **The preset:** expose it in `RCP_RammsBridge` (`/RammsUI/UI`). Open the preset in
   the editor and expose the function on `Map_UI`'s `RammsBridgeReceiver`.
3. **The allowlist:** add a `+CustomAllowedRemoteFunctionCalls=` line for it to
   `Config/DefaultRemoteControl.ini` in this repository. Without it the editor works,
   because there the allowlist is a per-user setting, and every package refuses the
   call. Test in a package.
4. **The other side:**
   - add it to [rammp-ui-bridge](https://github.com/rammp-org/rammp-ui-bridge)'s
     `docs/NODE_INTERFACE.md` and to the bridge itself;
   - give `ramms-ui-bridge-test` a command for it.

Prefer a JSON payload, as `UpdatePanel` and `UpdateDetectedObjects` take, to many
parameters. A field can then be added without a new function.

### Showing a new camera

Nothing in the app needs to change for a new camera. The sender sets the metadata,
and RammsUI does the rest:
- **The stream id and role:** `color` or `depth`, with a `GroupID` that pairs a depth
  stream with its colour stream.
- **The intrinsics,** and the **lens model** for a distorted camera, such as
  `equidistant` for the fisheyes.
- **The camera's pose,** relative to the robot's base.

A colour stream with a pose gets a projector in the Ellipsoid and Plane projections.
A depth stream paired with it feeds 3D depth and Point cloud. Use a channel and stream
id that aren't taken ([How it works](how_it_works.md#rmss-the-cameras)), and add the
camera to `camera_stream_node` in rammp-ui-bridge. RammsStreaming's
[metadata reference](https://github.com/rammp-org/ramms-streaming#metadata-json) has
every field.

### Reacting to the UI in a Blueprint

Get `URammsUISubsystem` from the world:
- bind `OnCustomUIEvent` for string-keyed events (`3DProjectionEnabled`,
  `PlanarProjectionEnabled`, `OnPGMStretchChanged`, …);
- bind `OnPropertyChanged` for property-store keys (`Settings.*`).

Send your own with `BroadcastCustomUIEvent` (or `…WithPayload`, `…WithProperties`)
and `SetProperty` (or `SetPropertyAsFloat`, `…AsBool`, …). Widgets and actors then
need no references to each other. RammsUI's
[Development guide](https://github.com/rammp-org/ramms-ui/blob/main/DEVELOPMENT.md)
covers the patterns and how to make a widget.

### Adapting the project's Blueprints from C++

RammsUI's features talk to interfaces, for example `IRammsCameraZoom` for anything the
zoom controls can zoom. When a project Blueprint should take part, add a component to
it at runtime rather than editing the Blueprint, as `Source/RammpUI` does:
- **`URammpCameraZoomSubsystem`** (a world subsystem) gives every camera with
  `BPI_Zoomable` a `URammpCameraZoomComponent`, which implements `IRammsCameraZoom`
  by calling the Blueprint's own functions. It does this when the world begins play
  and when such an actor spawns.
- **`URammpOrbitPointSubsystem`** does the same for the orbit camera, with
  `URammpOrbitPointComponent`. It moves the orbit point ahead of the chair by a setting.

The Blueprint stays as it is, and the plugin doesn't depend on the project.

### Changing content

`.uasset` and `.umap` files are binary and don't merge. Before editing a shared asset
(`Map_UI`, `W_RAMMS_UI`, a preset), check that nobody else has an open change to it,
and keep such changes in small PRs. A Remote Control preset is cooked only because
its folder is listed in `DirectoriesToAlwaysCook` (`Config/DefaultGame.ini`). A new
preset or other unreferenced asset elsewhere needs its folder added there.

## Testing

### In the editor

- **Real data:** [replay a robot recording](replaying_recordings.md) while playing
  `Map_UI`.
- **One surface at a time:** use `ramms-ui-bridge-test` (panels, objects, the camera
  overlay, events).
- **Console commands** (editor and Development builds):

  | Command | |
  |---|---|
  | `ramms.UI.Tap X Y` | Click the viewport at a pixel, through Slate |
  | `ramms.UI.TapWidget Name` | Click a widget by name |
  | `ramms.UI.TouchDrag X0 Y0 X1 Y1 [Seconds]` | Drag a finger, through Slate's touch events |
  | `ramms.UI.WidgetsAt X Y` | Log the widgets a touch there would hit, leaf first |
  | `ramms.Settings.Open` / `ramms.Settings.Close` | The settings panel |
  | `ramms.Connections` | Log the Connections rows |

- **Automation tests:** Session Frontend › Automation, or headless:

  ```powershell
  & "C:\Program Files\Epic Games\UE_5.8\Engine\Binaries\Win64\UnrealEditor-Cmd.exe" `
      "$PWD\RammpUI.uproject" -ExecCmds="Automation RunTests Ramms; Quit" -unattended -nullrhi -log
  ```

  RammsUI's are under `Ramms.UI`. Add tests for logic that doesn't need a screen, such
  as parsing, layout arithmetic and state machines.

### The UI streamer

`Scripts/UIStream/test/run.sh` tests the streamer on any Linux machine, without a
Jetson. It runs:
- a stand-in for RammpUI: `testapp.py` on Xvfb (`--source x`, the default here), or
  with `SOURCE=rammpui`, `fakeui.py` serving RammpUI's stream link (no X at all);
- the streamer, with a software encoder;
- headless Chromium viewers (Playwright).

The viewers check the picture, control (taps, drags and the wheel; fingers as touches with
`SOURCE=rammpui`, and as the mouse with two-finger scrolls with `--source x`), handover, the
`/status` endpoint and stop/start. `SOURCE=rammpui FAKEUI_ARGS=--no-touch` plays an older
RammpUI, without touches. It needs `python3-gi`,
the GStreamer plugins, and `node` with `playwright`; `SOURCE=x` also needs `xvfb` and
`python3-tk`.

```bash
Scripts/UIStream/test/run.sh                                   # x264enc
SOURCE=rammpui Scripts/UIStream/test/run.sh                    # RammpUI's link, no X
ENC=openh264enc EXTRA="--scale 0.5 --key k" URL="http://127.0.0.1:8099/?key=k" \
    EXPW=540 EXPH=960 Scripts/UIStream/test/run.sh             # another encoder, scaled, with a key
```

`unit.py` (run first by `run.sh`) covers the parts that need no display, RammpUI's
stream link included (against a stand-in RammpUI). RammpUI's end of the link is
`Source/RammpUI/RammpUIStream*`; the protocol is in `RammpUIStreamProtocol.h`.

### On the Jetson

`Scripts/UIStream/test/viewer.py` is a viewer without a browser, for testing on the
Jetson itself. It:
- connects as the page does, and decodes with the hardware decoder;
- can record what it receives to MP4;
- runs a script of steps: `control`, `tap X Y`, `drag X0 Y0 X1 Y1 [S]`, `scroll X Y N`,
  `snap FILE.png` and `wait S`.

That makes it a remote hand and camera for a running app. Packages leave
`UIStream/test` out, so copy it to the Jetson first:

```bash
scp Scripts/UIStream/test/viewer.py jetson:~      # from the repository root
ssh jetson
python3 viewer.py --seconds 30 --record run.mp4 \
    --script "wait 2; control; tap 0.9565 0.0193; wait 2; snap settings.png; scroll 0.5 0.6 10; wait 1; snap scrolled.png; release"
```

Coordinates are fractions of the picture. It exits non-zero when it gets no video,
a step fails, or the recording isn't finished, so a script can check a deployment.

## Style

- **C++:** follows the Unreal coding standard. The plugins carry a `.clang-format` and
  a pre-commit hook; format with clang-format before committing.
- **Comments say why,** especially for engine and platform workarounds. Many of the
  packaging and Jetson settings exist because of one specific driver or engine
  behaviour, and the comment is what stops someone undoing them.
- **Docs:** when you change how something works or is used, update this folder or
  the plugin's README in the same PR.
  - This folder is also published on the RAMMP docs site at `/rammp-ui/`
    (rammp-org/rammp-org.github.io composes it from `main`, every six hours).
    `doc/_meta.js` sets the sidebar's order and titles, so add a new page there.
  - Link pages with relative `.md` links. A link that leaves `doc/` (the README, a
    script) becomes a GitHub link on the site.
  - Never link the site by its absolute URL from `doc/`, and never leave a relative
    link that resolves to nothing. The site's link check fails on either, and that
    stops the whole site from deploying.
