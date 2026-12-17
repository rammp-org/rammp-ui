# How RammpUI works

RammpUI is the operator's screen for the RAMMP robot, a powered wheelchair with a
Kinova Gen3 arm. It is an Unreal Engine 5.8 application that runs on the chair's
Jetson AGX Orin, on its touchscreen, and on Windows for development. It does no
robotics itself. The robot's ROS 2 software sends it what to show, and gets back what
the operator taps.

This page covers:
- [the pieces](#the-pieces) and how they connect;
- [the two interfaces](#the-two-interfaces) the robot uses;
- [what is in the app](#inside-the-app);
- [how the 3D view is drawn](#the-3d-view);
- [what happens at startup](#startup).

## The pieces

```mermaid
flowchart LR
    subgraph Robot["On the robot (ROS 2)"]
        Orch["RAMMP Orchestrator<br/>and its engines"]
        Perc["Perception<br/>(tracker, segmenter)"]
        Cams["Scene, wrist and<br/>fisheye cameras"]
        Arm["Arm driver<br/>(/joint_states)"]
    end

    subgraph Bridge["rammp-ui-bridge (Docker)"]
        UIB["ui_bridge_node<br/>(Python)"]
        CSN["camera_stream_node<br/>(C++)"]
    end

    subgraph App["RammpUI (Unreal Engine 5.8)"]
        RC["Remote Control<br/>HTTP :30010 · WS :30020"]
        RMSS["RMSS stream server<br/>TCP :30030"]
        HUD["HUD, 3D view,<br/>camera overlay"]
    end

    Stream["rammpui-stream.sh<br/>(Jetson)"]
    Browser["Browsers on the LAN<br/>:8080, WebRTC"]

    Orch <--> UIB
    Perc --> UIB
    Arm --> UIB
    Cams --> CSN
    UIB <-->|"panels, objects, camera overlay;<br/>taps and button presses back"| RC
    CSN -->|"colour, depth, fisheyes<br/>with intrinsics, lens and pose"| RMSS
    RC --> HUD
    RMSS --> HUD
    HUD -. "the screen" .-> Stream
    Stream <-->|"video, and taps<br/>from one viewer"| Browser
```

| Piece | Where | What it does |
|---|---|---|
| **RammpUI** (this repository) | Jetson (Linux arm64) or Windows | The application: `Map_UI`, the project's Blueprints and two small C++ modules. Almost all of its code is in the RammsUI, RammsStreaming, RammsCore and RammsControl plugins (git submodules). |
| **[rammp-ui-bridge](https://github.com/rammp-org/rammp-ui-bridge)** | The robot, in a Docker container | The only thing that talks to both ROS 2 and RammpUI. `ui_bridge_node` turns the Orchestrator's state into panels and objects, and the operator's taps into Orchestrator calls. `camera_stream_node` forwards the cameras. |
| **RAMMP Orchestrator** | The robot | Decides what the robot does and what to ask the operator. RammpUI never talks to it directly. |
| **[ramms-tools](https://github.com/rammp-org/ramms-tools)** | A developer's machine | Python tools that stand in for the robot. `ramms-bag` replays a recording, `ramms-ui-bridge-test` pushes panels and objects, and the library is the bridge's RMSS client. See [Replaying robot recordings](replaying_recordings.md). |
| **`rammpui-stream.sh`** | The Jetson, next to the app | Streams the app's screen to browsers on the same network, and lets one of them drive it ([UI stream](jetson.md#streaming-the-ui-to-other-devices)). |

## The two interfaces

RammpUI listens; the bridge connects. Nothing in the app knows about ROS.

| Port | Interface | Direction | Carries |
|---|---|---|---|
| 30010 | Remote Control, HTTP | both | Calls on the `RCP_RammsBridge` preset (below) |
| 30020 | Remote Control, WebSocket | both | The same calls; the bridge uses this one |
| 30030 | RMSS (RammsStreaming), TCP | robot → UI | Camera frames with their metadata |
| 8080 | UI stream (Jetson only) | both | The viewer page, signalling, then WebRTC over UDP |

### Remote Control: what to show, and what was tapped

The bridge calls functions on a `RammsBridgeReceiver` actor in `Map_UI`, through the
**`RCP_RammsBridge`** preset (`/RammsUI/UI/RCP_RammsBridge`):

| Function | What it does in the UI |
|---|---|
| `UpdatePanel` | The engine panel at the bottom (`RAMMS_Panel`): a title, a message, buttons and progress, as one JSON payload (rammp-ui-bridge `docs/NODE_INTERFACE.md` §5.2). The same payload again changes nothing. |
| `UpdateDetectedObjects` | The detected objects: 2D boxes and POIs on camera images, 3D boxes and labels in the 3D view, and which one is selected. |
| `OpenCameraFeed` / `CloseCameraFeed` | Opens or closes the camera overlay (the "portal"). |
| `UpdateGuidanceZones` | Guidance zones sent on their own (`{"zones": [...]}`): places in the 3D view to show the user, such as where to park the chair. Zones can also come in a panel's JSON. See [Guidance zones](#guidance-zones). |
| `UpdateWorldState` | Logged and otherwise ignored: no longer in the bridge's schema, kept so an older bridge's call doesn't fail. |

What the operator does goes back the other way, as UI events:
- `object_tapped`, with the object, the pixel tapped on a camera image, or nothing
  for a deselect;
- button presses;
- `arm_control`, from the optional arm buttons: `home_arm` or `toggle_gripper`
  (see [Arm controls](arm_controls.md)).

The receiver's `UIEventsJson` property holds them with a sequence number. The bridge
subscribes to it through the preset's WebSocket, and `PollUIEvents(SinceSequence)`
returns the same events for a client that polls instead.

The robot display's arm (`BP_RAMMP_RemoteDisplay_LeftArm`) follows the arm's joint
states through `SetAllJointTargets` on its `RammsSkeletalPose` component, exposed by
the older `RCPS` preset.

Outside the editor, Remote Control refuses any function that isn't listed in
`Config/DefaultRemoteControl.ini`, because the WebSocket server listens on every
interface without authentication. Those functions are the only ones listed.
[Extending](extending.md#exposing-a-new-function-to-the-robot) covers adding one.

### RMSS: the cameras

[RammsStreaming](https://github.com/rammp-org/ramms-streaming#readme) is a binary
protocol over TCP. Each frame has a 32-byte header and a JSON metadata block, and is
sent raw, as LZ4, JPEG or PNG. The metadata gives the stream's id and role, the
camera's intrinsics and lens model, and its pose relative to the robot's base. The
stream server starts when `Map_UI` plays (`BP_MobileDisplayActor` calls `StartServer`
on port 30030), and any number of clients can connect.

| Channel | Stream id | Source |
|---|---|---|
| 0, 1 | `camera/scene/color`, `camera/scene/depth` | The scene camera, colour and 16-bit depth |
| 2, 4 | `engine/overlay`, `engine/overlay/depth` | What the active engine shows in the camera overlay (for example the wrist camera) |
| 3 | `engine/overlay/segmentation` | Segmentation masks for the overlay |
| 10–15 | `camera/fisheye_front_left/color` … `camera/fisheye_rear_right/color` | The chair's six fisheyes, as JPEG, with their equidistant lens and pose |

Streams are grouped by a `GroupID` and tagged with a role (`color`, `depth`, `mask`,
`infrared`), so a depth stream finds its colour stream without configuration.

## Inside the app

```mermaid
flowchart TB
    subgraph Map["Map_UI"]
        GM["GM_RammsUI (game mode)<br/>creates W_RAMMS_UI"]
        MD["BP_MobileDisplayActor<br/>RMSS server · projection manager ·<br/>projection events · chair outline"]
        RD["BP_RAMMP_RemoteDisplay_LeftArm<br/>the robot model"]
        BR["RammsBridgeReceiver<br/>the preset's functions"]
        SR["RammsStreamReceiver<br/>stands for the robot's base;<br/>3D detection markers"]
        OC["OrbitBlueprint<br/>the 3D view's camera"]
    end

    subgraph RUI["RammsUI subsystems"]
        BS["URammsBridgeSubsystem<br/>panel, objects, camera feed, UI events"]
        SS["URammsSettingsSubsystem<br/>settings panel, Connections"]
        US["URammsUISubsystem<br/>event bus, property store"]
        PM["URammsCameraProjectionManager<br/>one projector per camera"]
    end

    subgraph HUD["W_RAMMS_UI (the HUD)"]
        SB["RAMMS_StatusBar<br/>camera button, settings gear"]
        Portal["RAMMS_PassThroughPortal<br/>camera overlay"]
        Panel["RAMMS_Panel<br/>engine panel"]
        Tap["URammsWorldTapLayer<br/>taps and drags on the 3D view"]
    end

    BR --> BS
    BS --> Panel
    BS --> Portal
    BS --> SR
    SS --> US
    US --> MD
    MD --> PM
    Tap --> OC
    Tap --> BS
```

### The level: `Map_UI`

| Actor | Role |
|---|---|
| **`GM_RammsUI`** (game mode, from RammsUI) | Creates the HUD, `W_RAMMS_UI`. |
| **`BP_MobileDisplayActor`** | Starts the RMSS server. Owns the camera projection manager, the turning-radius mesh and the robot's outline. Handles the projection events from the settings: `3DProjectionEnabled`, `OnPGMStretchChanged`, `OnPGMMinDepthChanged` and `OnPGMMaxDepthChanged`. Its child actors are `BP_CameraProjectionActor` (the plane and ellipsoid meshes the cameras are projected onto), `BP_CollisionDetectionActor` (obstacle and drop-off colouring) and `BP_MobileViewsActor` (the virtual cameras). |
| **`BP_RAMMP_RemoteDisplay_LeftArm`** | The robot model, with the arm on the left as on RAMMP Gen 1, posed by `RammsSkeletalPose`. |
| **`RammsBridgeReceiver`** | What `RCP_RammsBridge`'s functions are bound to. It hands each call to `URammsBridgeSubsystem`, mirrors the UI events into `UIEventsJson`, and keeps the presets that bind it loaded (in a package nothing else holds them, and garbage collection would free them about a minute after launch). |
| **`RammsStreamReceiver`** | Stands for the robot's base: camera poses are relative to it. It holds the 3D detection markers (`URammsDetectionWorldMarkers`). |
| **`OrbitBlueprint`** (`Content/OrbitCamera`) | The 3D view's camera: drag to orbit, pinch to zoom. RammpUI's C++ adds a zoom that needs no pinch, and an orbit point that can sit ahead of the chair (below). |

### The HUD: `W_RAMMS_UI`

The HUD lives in RammsUI (`/RammsUI/UI/W_RAMMS_UI`), so other projects can use it.
It is designed for **portrait**, the touchscreen's orientation; landscape works but
isn't the priority.

- **The status bar** shows the arm's and chair's state. It has the camera overlay
  button in the middle and the settings gear at the right.
- **The 3D view** is the robot model, the cameras projected around it and the
  detected objects as 3D boxes with labels. Drag to orbit. Pinch, double-tap-and-drag
  or the zoom button zooms. Tap an object to select it.
- **The camera overlay** (`RAMMS_PassThroughPortal`) shows a camera image with the
  objects on it. It shows either the engine's view (**Robot view**) or the
  **Scene camera**. The robot opens and closes it; so does the camera button.
- **The engine panel** (`RAMMS_Panel`) shows what the active engine asks: a title,
  a message, up to four buttons a row, and progress.
- **Settings** (the gear) is a panel over the HUD:
  - camera projection, 3D depth limits and detail, point cloud style;
  - detection boxes, selection and the camera overlay;
  - the 3D view's orbit point, the zoom controls and the interface size;
  - **Connections**, which lists the device's addresses and each server's live state
    (Remote Control, RMSS, the UI stream and its viewers);
  - the version, **Reset all settings** and **Quit**.

  Settings are kept per user in `GameUserSettings.ini`. The full list is in
  [RammsUI's README](https://github.com/rammp-org/ramms-ui#settings-panel--rammssettingssubsystem).

The UI's parts talk through `URammsUISubsystem`, an event bus with typed events,
custom string-keyed events and a key-value property store. The level's Blueprints
listen for these:

| Event | Sent by | Handled by |
|---|---|---|
| `3DProjectionEnabled` | Settings (3D depth, Point cloud) | `BP_MobileDisplayActor`: the projection manager switches to the depth surface |
| `PlanarProjectionEnabled` | Settings (Plane) | `BP_CameraProjectionActor`: the plane mesh, `360Plane`, tagged `RammsProjectionPlane` so **Plane size** scales it |
| `EllipsoidalProjectionEnabled` | Settings (Ellipsoid) | `BP_CameraProjectionActor`: the bowl (`half_ellipsoid`) and its top half (`360EllipsoidTop`, a `URammsProjectionDomeComponent` that reads **Ellipsoid top height**) |
| `OnPGMStretchChanged`, `OnPGMMinDepthChanged`, `OnPGMMaxDepthChanged` | Settings (3D edge limit, nearest and farthest depth) | `BP_MobileDisplayActor`: `SetMaxEdgeStretch`, `SetMinDepth`, `SetMaxDepth` on the projection manager |
| `OnVisualizationLayerToggle`, `OnHighlight` (typed) | Visualization controls | `BP_MobileDisplayActor` (collision zones, the chair's outline) and `BP_CollisionDetectionActor` (obstacle and drop-off colouring) |

### The project's own C++

Most behaviour belongs in a plugin. The project keeps only what is specific to this
app.

| Module | What it does |
|---|---|
| **`RammpUI`** (`Source/RammpUI`) | The game module. At startup it puts the build's `git describe` into the project settings, where Settings › About reads it. It also adapts the project's Blueprint cameras to RammsUI's interfaces with components that subsystems add at runtime, so the Blueprints are left untouched. `URammpCameraZoomComponent` forwards RammsUI's zoom controls to `BPI_Zoomable` cameras. `URammpVirtualViewsComponent` offers BP_MobileViewsActor's cameras (`BPI_VirtualCameras`) to RammsUI's view button as ready-made views, on the previous view menu's top-down picture of the chair. `URammpOrbitPointComponent` moves the orbit camera's pivot ahead of the chair or behind it, by the **Orbit point** setting, and turns the view by itself while the **Turntable** setting is on (or at the rate the console variable `ramms.Orbit.Turntable` sets, when not 0). |
| **`RammpUIStartup`** (`Source/RammpUIStartup`) | Loads at `PostConfigInit`, before Remote Control. Outside the editor, Remote Control's web servers start only with `-RCWebControlEnable`, so this module adds the flag unless `-RCWebControlDisable` is given. |

## The 3D view

The cameras' images are drawn into the 3D scene around the robot model.

**The projection is generic.** It isn't built for any particular camera: every colour
stream that arrives with its intrinsics, lens model and pose gets its own projector,
however many the robot sends. A depth stream paired with it adds 3D. Today that is
the chair's six fisheyes and the scene camera (with depth). A wrist camera, or any
other camera the robot has, needs only to be sent the same way
([Showing a new camera](extending.md#showing-a-new-camera)); nothing in the app changes.

The **Projection method** setting picks how they are drawn.

| Method | Uses | How |
|---|---|---|
| **3D depth** (default) | The scene camera's colour and depth | Splats, a live look-alike of Gaussian splatting: each depth pixel a soft, see-through disc laid on its surface and coloured by the camera, overlapping its neighbours (`RammsPointCloud.ush`, `M_PointCloudSplat`). Before drawing, a GPU pass fills the depth camera's gaps: a pixel keeps its last reading for 3 frames, and small holes take their neighbours' depth where those lie on one surface (`M_DepthFill`; `Ramms.DepthFill 0` turns it off). The last 2 frames' splats stay drawn where they were in the world, fading, so gaps one frame leaves the ones before fill, while the chair drives too. With **Legacy depth view** on: Projective Grid Mapping (PGM), a grid mesh whose vertices are pushed to each depth pixel's 3D position on the GPU (`RammsPGM.ush`), textured with the colour image; edges stretched across a jump in depth are dropped (**3D edge limit**), and **3D detail** sets how many depth pixels the mesh uses. Either way, depth past **3D farthest depth** (6 m by default) is left out. |
| **Point cloud** | The same | The same depth, drawn as points (size, density, colour by camera, distance or height). |
| **Ellipsoid** | Every colour camera with a pose (today the fisheyes and the scene camera) | Each image is projected as a decal, through its own lens model, onto a bowl around the chair (3 m × 2 m, rising to 90 cm) and an optional dome above it (**Ellipsoid top height**). Where cameras overlap they blend, so the six fisheyes make one surround view. |
| **Plane** | The same | The same projection onto a flat floor, **Plane size** wide. |

Detected objects come from `UpdateDetectedObjects`. Each object has a normalized 2D
box and, when the tracker has one, a 3D pose and size in the camera's frame.
RammsUI draws:
- 3D boxes with labels in the 3D view;
- markers on the camera overlay's image;
- POIs for objects with no 3D pose.

The selected object (`selected_instance_id`) is drawn in amber on every surface, and
the others are dimmed. A box can fade or disappear as its object goes unseen (**Keep
boxes after last seen**).

The operator picks how the 3D boxes and the guidance zones look, each on its own
(Settings › **Box style** and **Zone style**):
- **Classic:** the filled box and flat zone outline from before.
- **Clean** (the default): corner brackets, firm edges and a ring at each box's base; zones
  with a soft floor glow and a solid outline. Nothing moves.
- **Vivid:** like a game. Glowing brackets; a new box locks on, and the selected one pulses,
  with a light sweeping up through it and a beam from its top. Zones get a wall of light,
  corner beams, and rings and chevrons that move until the zone is reached.

RammsUI's README (**3D boxes as points of interest**, **Guidance zones**) has the details.

**The robot's 3D map** (`ARammsMapMesh`: the mapper's mesh, sent over RMSS) can be drawn
four ways (Settings › 3D view › **Map style**):
- **Colour** (the default): as the camera saw it.
- **Muted:** with most of the colour taken out (**Muted colour** sets how much stays), so
  boxes and zones stand out.
- **Flat:** one even colour, shaded: grey or a soft tint picked with **Flat colour** (a dot
  shows it as you slide), and **Flat opacity** to see boxes, zones and the rest of the map
  through its walls.
- **Scan:** like a scan in a game, with its triangles drawn as glowing lines, height
  contours, and a ring sweeping out from the chair.

### Guidance zones

An engine can show the user where to go in the 3D view: a **chair target** (the chair's outline where it should end up, with the way it should face), a **floor area** or a **3D box**. Each is placed relative to the chair, the room's map, or a detected object's 3D box. A zone can carry a label and a state colour: target blue, ok green, warning amber, avoid red. A chair target turns green by itself once the chair is within its tolerance.

Zones come two ways, with the same JSON:
- a `"zones"` list in the engine's panel JSON (`RequestUserInput` / `UpdateUserInputPanel`), which the bridge already passes through. The zones show while that panel is up.
- `UpdateGuidanceZones` with `{"zones": [...]}`, for zones without a panel.

RammsUI's README has the format (**Guidance zones**): frames, shapes, units and examples. It also covers how zones look and the settings for that.

In the Clean and Vivid zone styles (above), parts of a zone's outline hidden behind the chair, an object or the map are drawn dashed and faint, so you can see what is behind something. The two materials this uses are in `/RammsUI/Materials`, which `DefaultGame.ini` always cooks.

**The depth sheet** (`ARammsDepthSheet`, a prototype) builds geometry from the depth
stream instead of projecting onto it. At up to a few rebuilds a second it unprojects
every few depth pixels through the camera's intrinsics and pose into a triangle mesh
(a `UDynamicMeshComponent`, built on a worker thread), drops triangles that span a
jump in depth, and fits near objects with upright boxes that it tracks between
rebuilds. It can remember the background behind them and paint the camera's image
on the mesh. It is off by default: `Ramms.DepthSheet [1|0|toggle]` in the console, or
`SetDepthSheetsEnabled` from a button, spawns one if the level has none. Off releases
the depth it asked for, so it costs nothing when hidden. It is the step before fusing
frames into a volume (TSDF).

## Startup

1. **`RammpUIStartup`** adds `-RCWebControlEnable`. Remote Control's HTTP server
   starts on 30010, bound to `localhost` by default, and its WebSocket server on
   30020, on every interface.
2. **`Map_UI`** loads (`GameDefaultMap`). `GM_RammsUI` creates `W_RAMMS_UI`, and
   `BP_MobileDisplayActor` starts the RMSS server on 30030.
3. **The operator's settings** are applied 0.5 s after the world starts, so the
   level's Blueprints are already listening.
4. **The bridge connects** to the WebSocket, registers `RCP_RammsBridge` and starts
   pushing panels and objects. `camera_stream_node` connects to RMSS and starts
   sending frames.
5. **On the Jetson**, `rammpui-x.sh` runs all this in a bare X session.
   `RAMMP_STREAM=1` starts the UI streamer beside it ([Jetson](jetson.md)).

The packaged app cooks `/Game`, `/RammsUI/UI` and `/RammsUI/Materials` whatever
references them (`DirectoriesToAlwaysCook` in `Config/DefaultGame.ini`). Nothing
references a Remote Control preset, so otherwise the package would ship without one.
