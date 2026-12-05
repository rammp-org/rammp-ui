# RammpUI

Unreal Engine 5.8 project implementing the user interface for the **RAMMP**
(Robotic Autonomous Mobile Manipulation Platform) prototype. Provides real-time
RGBD camera streaming, 3D point cloud (PGM) visualization, robot teleoperation,
modular UI layouts, and a Python-scriptable control layer.

## Architecture

```
┌──────────────────────────────────────────────────────────────────────┐
│                          RammpUI  (UE 5.8)                           │
│                                                                      │
│  ┌─────────────┐  ┌──────────────┐  ┌────────────┐  ┌─────────────┐  │
│  │  RammsCore  │  │CameraCapture │  │RammsAssets │  │  RammpUI    │  │
│  │             │  │              │  │            │  │  Module     │  │
│  │ Kinova Gen3 │  │ RGB / Depth  │  │ Meshes     │  │ Game logic  │  │
│  │ Wheelchair  │  │ Motion Vec   │  │ Materials  │  │ & maps      │  │
│  │ Gripper     │  │ Intrinsics   │  │ Textures   │  │             │  │
│  │ Sensors     │  │ Extrinsics   │  │            │  │             │  │
│  └──────┬──────┘  └──────┬───────┘  └────────────┘  └───────┬─────┘  │
│         │                │                                  │        │
│         │        ┌───────┴──────────────────────────────────┘        │
│         │        │                                                   │
│  ┌──────┴────────┴─────────────────────┐   ┌──────────────────────┐  │
│  │      RammsStreaming Plugin          │   │    RammsUI Plugin    │  │
│  │  RMSS binary protocol (TCP :30030)  │   │  Widgets · Camera    │  │
│  │  LZ4 / JPEG / PNG compression       │   │  PGM · Themes · HUD  │  │
│  │  Multi-channel subscription         │   │  Layout · EventBus   │  │
│  └──────────────┬──────────────────────┘   └──────────┬───────────┘  │
│                 │                                     │              │
├─────────────────┼─────────────────────────────────────┼──────────────┤
│  Remote Control │ API  (HTTP :30010 / WS :30020)      │              │
└─────────────────┼─────────────────────────────────────┼──────────────┘
                  │                                     │
        ┌─────────┴──────────┐              Operator tablet / desktop
        │   ramms-tools      │
        │   (Python)         │
        │  CLI / TUI / Lib   │
        └────────────────────┘
```

### Actor Hierarchy

The runtime scene is organized under a single top-level actor with four child
actors and several components:

```mermaid
flowchart TB
    MD["<b>BP_MobileDisplay</b><br/>(Level Actor)"]

    MD --> RD["<b>BP_RAMMP_RemoteDisplay</b><br/>Child Actor"]
    MD --> CD["<b>BP_CollisionDetection</b><br/>Child Actor"]
    MD --> MV["<b>BP_MobileViews</b><br/>Child Actor"]
    MD --> CP["<b>BP_CameraProjection</b><br/>Child Actor"]

    MD --- TurnRadius["Turning Radius<br/>Static Mesh"]
    MD --- OutlinePP["Outline Post Process<br/>(robot + turning radius)"]
    MD --- Sink["URammsStreamSink<br/>(TCP :30030)"]
    MD --- Bridge["URammsStreamCameraBridge"]
    MD --- ProjMgr["URammsCameraProjectionManager<br/>2D decal / 3D PGM"]

    RD -.- RCPS["Remote Control<br/>Preset (RCPS)"]
    RD -.- IRobot{{"IRammsRobotController"}}

    MV -.- VCams{{"BPI_VirtualCameras"}}
    VCams --- ZCam1["BP_Zoomable_Camera 1<br/>(BPI_Zoomable)"]
    VCams --- ZCam2["BP_Zoomable_Camera 2<br/>(BPI_Zoomable)"]
    VCams --- ZCamN["BP_Zoomable_Camera N<br/>(BPI_Zoomable)"]

    CP -.- PlanarMesh["Planar Projection<br/>Mesh"]
    CP -.- EllipMesh["Ellipsoidal Projection<br/>Mesh"]

    CD -.- ObstaclePP["Obstacle / Dropoff<br/>Post Process Material"]

    style MD fill:#4a90d9,color:#fff
    style RD fill:#5ba55b,color:#fff
    style CD fill:#c0392b,color:#fff
    style MV fill:#8e44ad,color:#fff
    style CP fill:#d4a017,color:#000
```

| Actor / Component | Role |
|---|---|
| **BP_MobileDisplay** | Top-level actor. Owns streaming components, projection manager, turning radius mesh, and outline post process. On BeginPlay: sets input mode (Game+UI), creates UI widgets (LayoutHost, layouts, pool), starts RMSS streaming server, binds UI subsystem events. |
| **BP_RAMMP_RemoteDisplay** | Implements `IRammsRobotController`. Registers with `URammsUISubsystem`, handles visualization/highlighting events, and emits state changes when the RCPS is updated by the Python ROS↔UE bridge. |
| **BP_CollisionDetection** | Listens for `ObstacleHeightChanged`, `DropoffDepthChanged`, `VisualizationLayerToggle`, and `HighlightChanged` events. Configures a post process material that colors objects above the obstacle height or below the dropoff depth. |
| **BP_MobileViews** | Implements `BPI_VirtualCameras`. Defines scene cameras (`BP_Zoomable_Camera` actors implementing `BPI_Zoomable`) and provides switching between them. |
| **URammpCameraZoomComponent** (C++, `Source/RammpUI/RammpCameraZoom`) | Added at start to every camera with `BPI_Zoomable` (the orbit camera, `BP_Zoomable_Camera`) by `URammpCameraZoomSubsystem`. Forwards RammsUI's zoom controls (`IRammsCameraZoom`: the zoom button and double-tap-and-drag) to `BPI_Zoomable`, and keeps the orbit camera's zoom where the operator put it when the camera eases back after 16 s idle (its pan still eases back). |
| **URammpOrbitPointComponent** (C++, `Source/RammpUI/RammpOrbitPoint`) | Added at start to the orbit camera (`OrbitBlueprint`, found by its `OrbitPoint` component) by `URammpOrbitPointSubsystem`. Moves the orbit point out in front of the wheelchair by RammsUI's **Orbit point ahead of the chair** setting (`URammsUserSettings::OrbitPointAheadCM`, 0 by default), along the chair's forward direction at the point's own height, easing there when the setting changes. It moves the camera actor's root rather than `OrbitPoint`, which the Blueprint resets; the camera keeps its distance, pitch and yaw. |
| **BP_CameraProjection** | Listens for `PlanarProjectionEnabled` and `EllipsoidalProjectionEnabled` custom UI events. Contains the meshes onto which 2D image decals are projected. |

### Robot ↔ UI Data Flow

Two communication channels connect the physical robot to the Unreal Engine
interface: the **Remote Control Preset** (RCPS) for bidirectional command and
state data, and the **RMSS streaming protocol** for camera data.

```mermaid
flowchart LR
    subgraph Robot["Physical Robot"]
        Arm["Kinova Gen3<br/>Arm"]
        Base["Wheelchair<br/>Base"]
        Cameras["RGBD<br/>Cameras"]
        Sensors["IMU / Bumpers<br/>/ E-Stop"]
    end

    subgraph PythonBridge["Python ROS ↔ UE Bridge"]
        ROS["ROS 2<br/>Topics / Services"]
        RC_Client["Remote Control<br/>Client"]
        StreamClient["RMSS Stream<br/>Client"]
    end

    subgraph UE["Unreal Engine"]
        subgraph CommandPath["Command & State Path"]
            RCWS["Remote Control<br/>WebSocket :30020"]
            RCPS["Remote Control<br/>Preset (RCPS)"]
            RemoteDisp["BP_RAMMP_RemoteDisplay<br/>(IRammsRobotController)"]
            Subsystem["URammsUISubsystem<br/>Events · Properties · State"]
            UIWidgets["UI Widgets<br/>(Arm, RAMMP Gen1, Status, etc.)"]
        end

        subgraph CameraPath["Camera Data Path"]
            RMSS["RMSS Server<br/>TCP :30030"]
            SinkComp["URammsStreamSink"]
            BridgeComp["URammsStreamCameraBridge"]
            Provider["Camera Provider"]
            CamWidget["URammsCameraWidget"]
            ProjMgr["URammsCameraProjectionManager"]
        end
    end

    %% Robot to Python
    Arm <-->|"joint states /<br/>commands"| ROS
    Base <-->|"velocity /<br/>odometry"| ROS
    Sensors -->|"telemetry"| ROS
    Cameras -->|"RGBD frames"| ROS

    %% Python to UE — commands/state
    ROS <--> RC_Client
    RC_Client <-->|"HTTP / WS"| RCWS
    RCWS <--> RCPS
    RCPS <--> RemoteDisp
    RemoteDisp <-->|"register /<br/>events"| Subsystem
    Subsystem <--> UIWidgets

    %% Python to UE — camera
    ROS --> StreamClient
    StreamClient -->|"LZ4 / JPEG /<br/>PNG frames"| RMSS
    RMSS --> SinkComp
    SinkComp --> BridgeComp
    BridgeComp --> Provider
    Provider --> CamWidget
    Provider --> ProjMgr

    style Robot fill:#2c3e50,color:#fff
    style PythonBridge fill:#1a5276,color:#fff
    style CommandPath fill:#1e8449,color:#fff
    style CameraPath fill:#6c3483,color:#fff
```

| Path | Protocol | Direction | Data |
|------|----------|-----------|------|
| **Command & State** | UE Remote Control (HTTP :30010 / WS :30020) | Bidirectional | Joint targets, velocities, gripper commands, mode changes, e-stop, battery, robot state |
| **Camera Streams** | RMSS binary (TCP :30030) | Robot → UE | Color frames, depth frames, camera intrinsics, camera extrinsics, image masks |

### UI Event Architecture

The `URammsUISubsystem` event bus drives communication between actors and
widgets. Events are either built-in typed delegates or custom string-keyed
events with struct payloads.

```mermaid
flowchart TB
    subgraph EventBus["URammsUISubsystem — Event Bus"]
        VizToggle["VisualizationLayerToggle<br/>(FName Layer, bool)"]
        Highlight["HighlightChanged<br/>(FName Target, FLinearColor)"]
        StateBC["OnRobotStateChanged<br/>(FRammsRobotState)"]
        PropChanged["OnPropertyChanged<br/>(FName Key, Value)"]
        CustomEvt["OnCustomUIEvent<br/>(FName EventName, Payload)"]
    end

    subgraph CustomEvents["Custom UI Events (string-keyed)"]
        Evt3D["3DProjectionEnabled<br/>(bool)"]
        EvtPlanar["PlanarProjectionEnabled<br/>(bool)"]
        EvtEllip["EllipsoidalProjectionEnabled<br/>(bool)"]
        EvtObst["ObstacleHeightChanged<br/>(float)"]
        EvtDrop["DropoffDepthChanged<br/>(float)"]
    end

    subgraph Emitters["Event Emitters"]
        RemDisp["BP_RAMMP_RemoteDisplay<br/>(RCPS updates)"]
        Widgets["UI Widgets<br/>(user interaction)"]
    end

    subgraph Listeners["Event Listeners"]
        RemDisp2["BP_RAMMP_RemoteDisplay"]
        CollDet["BP_CollisionDetection"]
        CamProj["BP_CameraProjection"]
        MobDisp["BP_MobileDisplay"]
        ProjMgr2["ProjectionManager"]
        AllWidgets["All Themed Widgets"]
    end

    %% Emitters fire events
    RemDisp -->|"state updates"| StateBC
    RemDisp -->|"property updates"| PropChanged
    Widgets -->|"user commands"| CustomEvt
    Widgets -->|"toggle layers"| VizToggle
    Widgets -->|"set highlight"| Highlight

    %% Custom events
    CustomEvt --- Evt3D
    CustomEvt --- EvtPlanar
    CustomEvt --- EvtEllip
    CustomEvt --- EvtObst
    CustomEvt --- EvtDrop

    %% Listeners subscribe
    VizToggle -->|"collision zones"| MobDisp
    VizToggle -->|"obstacle / dropoff layers"| CollDet
    Highlight -->|"chair outline color"| MobDisp
    Highlight -->|"obstacle highlighting"| CollDet
    StateBC --> AllWidgets

    Evt3D -->|"switch 2D↔3D"| ProjMgr2
    EvtPlanar --> CamProj
    EvtEllip --> CamProj
    EvtObst --> CollDet
    EvtDrop --> CollDet
    Highlight --> RemDisp2

    style EventBus fill:#2c3e50,color:#fff
    style CustomEvents fill:#1a5276,color:#fff
    style Emitters fill:#1e8449,color:#fff
    style Listeners fill:#6c3483,color:#fff
```

| Event | Emitter(s) | Listener(s) | Purpose |
|-------|-----------|-------------|---------|
| `VisualizationLayerToggle` | Toolbar / UI widgets | BP_MobileDisplay (turning radius), BP_CollisionDetection (obstacle/dropoff layers) | Toggle visibility of 3D visualization overlays |
| `HighlightChanged` | Toolbar / UI widgets | BP_MobileDisplay (chair outline), BP_CollisionDetection, BP_RAMMP_RemoteDisplay | Change highlight colors on robot meshes and overlays |
| `OnRobotStateChanged` | BP_RAMMP_RemoteDisplay | Status panel, arm/RAMMP Gen1 controllers, all subscribed widgets | Broadcast updated robot telemetry (speed, battery, mode, joint states) |
| `OnPropertyChanged` | BP_RAMMP_RemoteDisplay | Any widget observing a specific key | Notify that a key-value property in the store was modified |
| `3DProjectionEnabled` | UI toggle | ProjectionManager | Switch between 2D decal and 3D PGM camera projection |
| `PlanarProjectionEnabled` | UI toggle | BP_CameraProjection | Enable/disable planar decal projection mesh (`360Plane`, tagged `RammsProjectionPlane`, so RammsUI's **Plane size** setting sizes it: 10 m by default) |
| `EllipsoidalProjectionEnabled` | UI toggle | BP_CameraProjection | Enable/disable ellipsoidal decal projection mesh: RammsUI's bowl (`half_ellipsoid`, 3 m x 2 m across, from the floor up to its rim at 90 cm) and its top half (`360EllipsoidTop`, a `URammsProjectionDomeComponent`), which reaches the **Ellipsoid top height** setting above the rim (1 m by default; Open leaves the bowl) |
| `ObstacleHeightChanged` | UI slider | BP_CollisionDetection | Adjust height threshold for obstacle coloring |
| `DropoffDepthChanged` | UI slider | BP_CollisionDetection | Adjust depth threshold for dropoff coloring |

## Plugins

All plugins are **git submodules**. Clone with `--recurse-submodules` or run
`git submodule update --init --recursive` after cloning.

| Plugin | Purpose |
|--------|---------|
| **RammsUI** | UI widgets, camera widget, projection/PGM, styling, event bus, robot command dispatch, layout management, orientation support, themes |
| **RammsStreaming** | TCP-based RMSS binary streaming protocol, streaming subsystem, source/sink components |
| **RammsCore** | Robot-specific components — skeletal pose, kinematic chains, Kinova Gen3 controller, wheelchair, gripper |
| **CameraCapture** | UE scene capture → streaming bridge (RGB, depth, motion vectors, intrinsics/extrinsics) |
| **RammsAssets** | Shared meshes, materials, and textures used across the project |
| **RammsControl** | Control-surface model: how a robot describes the controls it offers, and how any input source drives them (RammsCore and RammsUI depend on it) |

### Plugin Dependency Chain

```
RammsUI ──→ RammsStreaming ──→ CameraCapture
  │
  └─ (uses) RammsCore, RammsAssets

RammsCore, RammsUI ──→ RammsControl
```

## Key Features

### 1. Camera System
Multi-camera provider architecture with a streaming bridge. Display modes
include Fullscreen, Windowed, and Corner overlay. The camera widget maintains
aspect ratio automatically and switches between live simulation feeds and
external RGBD streams. Streams are associated via metadata-driven GroupID and
Role tags, enabling automatic depth-to-color stream linking and format-aware
depth scaling.

### 2. 3D Projection (PGM)
GPU-accelerated depth-to-3D mesh reconstruction via World Position Offset
materials and the `RammsPGM.ush` shader. A CPU fallback path is available for
platforms without compute shader support. Depth frames from the streaming
pipeline drive real-time point cloud visualization projected into world space.

### 3. Layout System
Orientation-aware layout host with crossfade transitions between arrangements.
Widgets are managed through a pool and reparented on layout change. Portrait
and landscape modes are auto-detected, enabling tablet-friendly operation.

### 4. Theme System
Subsystem-driven runtime theme switching. Ships with dark and light built-in
themes; custom themes can be authored as `UDataAsset` instances and hot-swapped
at runtime without restarting the application.

### 5. Robot Control
Interface-based command dispatch decouples the UI from specific robot hardware.
Includes status panels, arm and base controllers, and a virtual joystick widget
for direct teleoperation.

### 6. Event Bus
`URammsUISubsystem` provides typed events, custom events with struct payloads,
a key-value property store, and state broadcast notifications. All UI modules
communicate through this central bus rather than direct references.

### 7. Streaming Protocol (RMSS)
Bidirectional binary protocol over TCP with LZ4, JPEG, and PNG compression
options. Supports multi-channel subscription so clients can selectively receive
camera, depth, or sensor channels without excess bandwidth.

## Network Ports

| Service | Port | Protocol |
|---------|------|----------|
| UE Remote Control HTTP | 30010 | REST API |
| UE Remote Control WebSocket | 30020 | WebSocket |
| RMSS Binary Streaming | 30030 | Custom TCP |
| UI stream viewer page and signalling (`rammpui-stream.sh`, Jetson) | 8080 | HTTP / WebSocket, then WebRTC over UDP |

## Getting Started

### Prerequisites

- **Unreal Engine 5.8** (source or launcher build)
- **Visual Studio 2022** with C++ game development workload
- **Python ≥ 3.10** (optional — for external tools via [ramms-tools](https://github.com/rammp-org/ramms-tools))

### Clone & Build

```bash
git clone --recurse-submodules git@github.com:rammp-org/rammp-ui.git
```

Open `RammpUI.uproject` in UE 5.8 Editor, or generate project files manually:

```bash
# Windows — generate VS solution
"C:\Program Files\Epic Games\UE_5.8\Engine\Build\BatchFiles\GenerateProjectFiles.bat" RammpUI.uproject
```

Then open `RammpUI.sln` in Visual Studio and build (Development Editor).

### First Run

1. Open the project in UE Editor
2. The default map (`Map_UI`) loads automatically
3. Remote Control API plugin is enabled by default
4. Press **Play** — the RMSS streaming server starts on port 30030

## Project Structure

```
RammpUI/
├── Source/RammpUI/          # Project-level C++ game module (minimal)
├── Content/                 # Blueprint assets, levels, UI maps
│   └── Maps/Map_UI          # Default UI map
├── Config/                  # UE project settings
├── Plugins/
│   ├── RammsUI/             # UI plugin (main) — widgets, camera, PGM, themes
│   ├── RammsStreaming/      # RMSS binary streaming protocol
│   ├── RammsCore/           # Robot components (arm, wheelchair, gripper)
│   ├── CameraCapture/       # Scene capture → streaming bridge
│   ├── RammsAssets/         # Shared meshes, materials, textures
│   └── RammsControl/        # Control-surface model (robot controls, input sources)
├── Scripts/                 # Standalone Python utilities
│   ├── send_notification.py # Push notifications via Remote Control API
│   └── set_status.py        # Update status panel via Remote Control API
├── RammpUI.uproject         # UE project descriptor
└── RammpUI.sln              # Visual Studio solution
```

## Camera & Streaming Pipeline

Two camera data paths are supported. See the **Robot ↔ UI Data Flow** diagram
above for the full end-to-end picture.

**Live simulation cameras** (within UE):
```
SceneCaptureComponent2D → CameraCapture → StreamSourceComponent → RMSS server
                                                                       ↓
                         RammsCameraWidget ← CameraProvider ← StreamSinkComponent
```

**External camera replay** (Robot → Python → UE):
```
Robot RGBD cameras → ROS 2 → Python bridge → RMSS TCP :30030
                                                     ↓
                               StreamSinkComponent → StreamCameraBridge
                                                          ↓
                                    CameraProvider → RammsCameraWidget
                                                          ↓
                     ProjectionManager → 2D Decal / 3D PGM projectors
```

The `StreamCameraBridge` is demand-driven: it only produces CPU-side raw data
when a subscriber explicitly requests it (e.g., CPU PGM mode). GPU subscribers
(camera widget, GPU PGM) receive texture references directly without readback.

**Stream associations:** Streams are grouped by `GroupID` metadata and tagged
with roles (`color`, `depth`, `mask`, `infrared`). The `StreamCameraBridge`
tracks a persistent channel→stream_id mapping and re-registers streams when the
sender's `stream_id` metadata override changes. The projection manager uses
GroupID+Role matching to automatically link depth streams to their corresponding
color projectors and apply appropriate depth format scaling.

## Python Tools

Install [ramms-tools](https://github.com/rammp-org/ramms-tools) for external
streaming clients, control, monitoring, and replaying robot recordings:

```bash
pip install -e path/to/ramms-tools          # Core library + CLI
pip install -e 'path/to/ramms-tools[all]'   # + TUI + compression + EXR support
```

Connect to RMSS port **30030** for frame streaming. Key commands:

| Command | Description |
|---------|-------------|
| `ramms-tui` | Interactive terminal dashboard (arm, RAMMP Gen1, IMU, streaming) |
| `ramms-kinova` | Kinova Gen3 arm control CLI |
| `ramms-gripper` | Gripper control CLI |
| `ramms-rammp-gen1` | RAMMP Gen1 motor control CLI |
| `ramms-imu` | IMU data streaming with coordinate frame transforms |
| `ramms-stream` | RMSS stream monitor (FPS, bandwidth, dropped frames) |
| `ramms-stream-test` | Send synthetic or captured camera frames to UE |
| `ramms-notify` | Push UI notifications |
| `ramms-status` | Update status panel (battery, speed, mode, e-stop) |
| `ramms-bag` | Replay a ROS 2 bag recorded on the robot into the UI (see [Replaying robot recordings](#replaying-robot-recordings)) |
| `ramms-ui-bridge-test` | Exercise every `RammsBridgeReceiver` surface the RAMMP UI bridge drives, without ROS ([docs](https://github.com/rammp-org/ramms-tools#ramms-ui-bridge-test--rammp-ui-bridge-interfaces)) |

## Replaying robot recordings

[`ramms-bag`](https://github.com/rammp-org/ramms-tools#ramms-bag--replay-a-recorded-rammp-bag-into-rammpui)
(in ramms-tools) plays a ROS 2 bag recorded on the robot into this UI. It goes
through the same interfaces the robot uses: RMSS for the cameras, and Remote
Control (`RammsBridgeReceiver`) for the detected objects and the robot
display's joints. Neither the robot nor a ROS install is needed, so the UI can
be developed and checked against real data at a desk.

```bash
pip install -e path/to/ramms-tools
# then, in UE 5.8: open RammpUI.uproject (Map_UI loads) and press Play
ramms-bag info path/to/bag                               # what the recording holds, and what it can show
ramms-bag play path/to/bag --start 25 --end 45           # cameras, objects, joints, wrist camera
ramms-bag play path/to/bag --overlay segmentation        # the segmenter's masks and boxes in the overlay window
ramms-bag play path/to/bag --positions derived --verify  # 2D only, as the bridge sends; check the 3D markers
```

A bag is a rosbag2 directory (`metadata.yaml` plus `.db3` files); extract a
zipped one first.

| In the UI | From the bag |
|---|---|
| Scene camera (`camera/scene/color`, `camera/scene/depth`) and its point cloud | The scene camera's colour and depth, with intrinsics and its pose from TF |
| 2D boxes and POIs | The tracker's objects (`/perception/object_detections`), with staleness from real sightings |
| 3D markers and labels: `RammsDetectionWorldMarkers` on Map_UI's `RammsStreamReceiver`, `RammsDetectionWorldLabels` in `W_RAMMS_UI` | Each object's 3D pose, or with `--positions derived` placed by RammsUI from depth |
| Overlay window (`engine/overlay`, its depth and segmentation data streams) | The wrist camera, or the segmentation masks with the segmenter's boxes |
| Robot display | The arm's `/joint_states` |

When it ends (or on Ctrl-C) the UI is put back: detections cleared, the
overlay window closed, joints restored. The full walkthrough is in ramms-tools'
[Running a bag through RammpUI, step by step](https://github.com/rammp-org/ramms-tools#running-a-bag-through-rammpui-step-by-step).
It covers showing the segmentation masks, what `--verify` checks, and what each
error means.

## Packaging

### Windows (Win64)

Package from the editor (**Platforms → Windows → Package Project**) or via
command line:

```powershell
& "C:\Program Files\Epic Games\UE_5.8\Engine\Build\BatchFiles\RunUAT.bat" `
    BuildCookRun `
    -project="$PWD\RammpUI.uproject" `
    -targetplatform=Win64 -clientconfig=Development `
    -build -cook -stage -pak -archive `
    -archivedirectory="$PWD\Packaged\Win64"
```

### Linux ARM64 (Nvidia Jetson)

UE 5.8's bundled **RemoteControl** and **WebSocketNetworking** plugins restrict
certain modules to `Win64 / Mac / Linux` via `PlatformAllowList`, which excludes
`LinuxArm64`. To work around this the build script copies both plugins into the
project, strips the allow-list, packages, then cleans up.

**Prerequisites:**

- UE 5.8 with Linux ARM64 cross-compilation toolchain installed (via Epic
  Games Launcher → Engine → Target Platforms → Linux ARM64).
- PowerShell 5.1+ (included with Windows 10/11).

**Quick start:**

```powershell
.\Scripts\BuildLinuxArm64.ps1                       # Development build
.\Scripts\BuildLinuxArm64.ps1 -Config Shipping      # Shipping build
```

**Options:**

| Parameter     | Default                                       | Description                              |
|---------------|-----------------------------------------------|------------------------------------------|
| `-EnginePath` | `C:\Program Files\Epic Games\UE_5.8`         | UE installation root                     |
| `-Config`     | `Development`                                 | `Development` or `Shipping`              |
| `-ArchiveDir` | `<Project>\Packaged\LinuxArm64`               | Output directory for the packaged build  |
| `-NoClean`    | *(off)*                                       | Keep copied plugins after build          |

**What the script does:**

1. Copies `RemoteControl` (from `Engine/Plugins/VirtualProduction/`) and
   `WebSocketNetworking` (from `Engine/Plugins/Experimental/`) into `Plugins/`.
2. Removes `PlatformAllowList` from every module entry in the copied `.uplugin`
   files so that UBT compiles them for LinuxArm64.
3. Records the version (`Scripts/WriteVersionStamp.ps1`), then runs
   `RunUAT BuildCookRun` targeting LinuxArm64.
4. Deletes the copied plugins (unless `-NoClean` is passed).
5. Edits the package's launch script (`RammpUI-Arm64.sh`). It puts a newer
   Vulkan loader first on `LD_LIBRARY_PATH`, exports `XMODIFIERS=@im=none` (so
   GNOME's on-screen keyboard stays shut) and passes `-RCWebControlEnable` and
   `-norelativemousemode`.
6. Adds `rammpui-x.sh` next to it, to run the app without the desktop (below).

**The version.** Settings > About shows the build's `git describe --tags --always --long`
(e.g. `v0.3.0-0-g28db32d`). Commits, checkouts and fetches rebuild with the new
version by themselves. A tag made locally does not, since it moves no file the
build watches, so the packaging scripts (this one and `BuildWindowsX86_64.ps1`)
record the version first with `Scripts/WriteVersionStamp.ps1`. After tagging,
run that script before building from an IDE.

**On the device:**

- **Touch.** The launch script passes `-norelativemousemode`. With relative
  mouse mode on, SDL3 grabs the window's touches on X11 and holds them back:
  buttons need a long press and drags (the orbit camera) don't arrive at all.
  RammsUI also sets `UE_NORELATIVEMOUSEMODE` when it finds a touchscreen, but
  UE reads that only once, the first time it switches mouse mode, and on the
  Jetson that wasn't enough. Starting the binary directly, without the script,
  pass `-norelativemousemode` yourself.

- **Vulkan loader.** UE 5.8 uses the system Vulkan loader only if it is newer
  than 1.3.204, and has no loader of its own for ARM64. Ubuntu 22.04 ships
  1.3.204, so the app stops at an "Unable to initialize Vulkan" box, which on
  the device looks like a hang. The launch script puts
  `$RAMMP_VULKAN_LOADER_DIR` first on `LD_LIBRARY_PATH`. It defaults to
  `~/Vulkan-Loader/build/loader`, a local build of
  [KhronosGroup/Vulkan-Loader](https://github.com/KhronosGroup/Vulkan-Loader)
  (1.4.368 works; any loader newer than 1.3.204 should). If that directory has
  no `libvulkan.so.1`, the script prints a warning and the system loader is
  used. To use a different loader:
  `RAMMP_VULKAN_LOADER_DIR=/path/to/loader ./RammpUI-Arm64.sh`. The log line
  `Installed Vulkan Loader instance version` shows which version was loaded.
- **Frame cap and scalability.** `Config/LinuxArm64/LinuxArm64GameUserSettings.ini`
  caps the frame rate at 24 FPS and sets global illumination, shadows,
  reflections, post-process and anti-aliasing to Medium (`1`). The other groups
  stay at Epic. At reflections `1`, Lumen reflections are off and screen-space
  reflections are used. Low is `0`, if the Orin needs more headroom.
  - The cap must be `FrameRateLimit` in that file. At startup GameUserSettings
    applies `FrameRateLimit` on top of any `t.MaxFPS` from an Engine ini, and
    its default `0` means uncapped.
  - These values are defaults. The device's own `GameUserSettings.ini`
    overrides them, so a device that ran an older build keeps its old values.
    That file is `<package>/RammpUI/Saved/Config/LinuxArm64/GameUserSettings.ini`
    for a Development build, and replacing the package folder resets it. For a
    Shipping build it is
    `~/.config/Epic/RammpUI/Saved/Config/LinuxArm64/GameUserSettings.ini`, and
    it survives redeploys.
  - On such a device, **stop the app first** (it rewrites this file when it
    exits). Then delete the `FrameRateLimit` and `sg.` lines from the file, or
    delete the file, and start the app again.
- **Check what is live** (Development build):
  `./RammpUI-Arm64.sh -ExecCmds="t.MaxFPS,sg.GlobalIlluminationQuality,sg.ShadowQuality"`
  writes each value, and what set it, to the log.

> **Note:** The copied plugins are only needed during the build. They must not
> be committed — the engine's own copies are used for Win64 editor/runtime.

**A session without the desktop (`rammpui-x.sh`):**

Touch responds much better without GNOME, because touches reach the app directly, with no compositor, gestures or on-screen keyboard in between. Each package has `rammpui-x.sh` next to `RammpUI-Arm64.sh`. It starts a bare X server on its own virtual terminal with only RammpUI in it:
- rotates the screen (right by default) and maps the touchscreen onto it;
- turns off screen blanking and hides the cursor;
- runs `RammpUI-Arm64.sh`.

Quitting the app (Settings > Quit) ends the session.

One-time setup on the Jetson:

```
# Boot to a text console instead of the desktop:
sudo systemctl set-default multi-user.target
# Let X start from an SSH session, not only from the local console:
ls /usr/lib/xorg/Xorg.wrap || sudo apt install xserver-xorg-legacy
printf 'allowed_users=anybody\nneeds_root_rights=yes\n' | sudo tee /etc/X11/Xwrapper.config
sudo apt install xinit x11-xserver-utils xinput
sudo reboot
```

Then, from a terminal or over SSH:

```
cd RammpUI-<version>-LinuxArm64
tmux new -s rammpui ./rammpui-x.sh     # tmux keeps it running if SSH drops
```

- **Arguments** after the script go to RammpUI (for example `./rammpui-x.sh -fullscreen`).
- **Settings,** as environment variables:
  - `RAMMP_ROTATE`: `normal`, `left`, `right` (the default) or `inverted`; empty leaves the rotation as X starts it.
  - `RAMMP_TOUCH`: part of the touchscreen's name in `DISPLAY=:0 xinput list`, if it isn't called "touch".
  - `RAMMP_OUTPUT`: the display output, when there are several.
  - `RAMMP_VT`: the virtual terminal X runs on (default 7).
  - `RAMMP_PACKAGE`: another package folder.
- **Stopping:** Settings > Quit, Ctrl-C in its terminal, or `pkill -f RammpUI`.
- **The desktop again:** `sudo systemctl start gdm` for this boot, or `sudo systemctl set-default graphical.target` for good. The script refuses to start while the desktop's X server is running.
- **Streaming the UI as well:** `RAMMP_STREAM=1 ./rammpui-x.sh` also starts `rammpui-stream.sh` in the session (below); `RAMMP_STREAM_ARGS` passes it options.

**Streaming the UI to other devices (`rammpui-stream.sh`):**

UE's Pixel Streaming does not build for Linux arm64. Pixel Streaming 2's WebRTC library (EpicRtc) ships no aarch64 build and its source isn't public, and neither plugin has a Jetson encoder. So on the Jetson the UI is streamed from outside the engine. Each package has `rammpui-stream.sh` (and `UIStream/`) next to `RammpUI-Arm64.sh`:

- **What it does.** It captures the X display RammpUI runs on (`ximagesrc`) and encodes it with the Jetson's hardware H.264 encoder (`nvv4l2h264enc`, through the VIC and NVENC rather than the CPU). Each viewer gets the stream over its own WebRTC connection (`webrtcbin`), all sharing one capture and one encode.
- **Viewing.** Open `http://<jetson>:8080/` in a browser on a phone, tablet or laptop on the same network. The picture fits the window. ⛶ goes full screen.
- **Control (optional).** **Control** in the page lets that viewer's taps and drags drive the UI, replayed on the X display as a mouse. One viewer has control at a time: taking it takes it from whoever had it, and they're told. `--no-control` makes the stream view-only. A tap is a click and a drag a drag. A mouse wheel, a trackpad's scroll or a two-finger drag on a touchscreen scrolls, sent as wheel steps, so Settings and other lists scroll from the viewer. Pinch isn't sent.
- **Load.** The capture and encoder run only while someone watches, and stop 5 s after the last viewer leaves.
- **On the Jetson's own screen.** Settings > Connections has a "UI stream (browsers)" row: whether the streamer is running, the address to open, and each browser watching (its address, whether it has control, for how long). RammpUI reads these from the streamer's `/status`, which it serves to the Jetson itself only. If the streamer runs on another port, set `ramms.UIStream.Port` to match.

One-time setup on the Jetson (the encoder comes with JetPack):

```
sudo apt install python3-gi gir1.2-gst-plugins-bad-1.0 gstreamer1.0-plugins-good \
     gstreamer1.0-plugins-bad gstreamer1.0-nice gstreamer1.0-x
```

Then, with RammpUI running (on the desktop, or in the bare X session):

```
./rammpui-stream.sh                    # or: RAMMP_STREAM=1 ./rammpui-x.sh
```

- **Options** (`./rammpui-stream.sh --help`):
  - `--port` (8080);
  - `--fps` (30);
  - `--bitrate` in kbit/s (6000);
  - `--scale`, to stream smaller (e.g. 0.5);
  - `--no-control`;
  - `--key <k>`, so viewers must open `http://<jetson>:8080/?key=<k>`;
  - `--max-viewers` (4);
  - `--display` (default `$DISPLAY`, else `:0`).
- **Network.** Viewers must be on the robot's network: no STUN or TURN is set up, and the WebRTC media goes over UDP between the two. A browser's ordinary `http://` page is enough, since receiving WebRTC doesn't need HTTPS. The browser must allow WebRTC's direct UDP: Vivaldi and Brave can block it in their privacy settings (the page then says the video could not connect), so use Chrome, Edge, Safari or Firefox, or allow WebRTC for the page.
- **Off the Jetson,** it falls back to software H.264 (`x264enc`, then `openh264enc`). `Scripts/UIStream/test/run.sh` tests the whole thing without a Jetson: it runs a stand-in app on Xvfb, with headless Chromium viewers checking the picture, control (taps, drags, wheel and two-finger scrolls), handover and stop/start. On the Jetson itself, `Scripts/UIStream/test/viewer.py` is a viewer without a browser: it receives and decodes the stream, can record it, and can take control and run a script of taps, drags and scrolls.

## License

MIT — see [LICENSE](LICENSE) for details.
