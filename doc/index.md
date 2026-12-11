# RammpUI

RammpUI is the operator's touchscreen for the RAMMP robot: an Unreal Engine 5.8 interface for a powered wheelchair with a Kinova Gen3 arm. It shows what the robot sees and what it found, and asks the person in the chair what to do. It runs full screen on the chair's Jetson AGX Orin, and on Windows.

<p align="center">
  <img src="images/readme/hero.webp" width="100%" alt="Four RammpUI screens from the Jetson: the 3D view with the scene camera's depth and the objects the robot found, the camera overlay with the fridge, table and microwave boxed, the six fisheye cameras projected around the chair, and a task in progress in the engine panel">
</p>

## What it does

- **A 3D view of the robot,** posed by the arm's joint states, with every camera the robot streams projected around it: as 3D depth, a point cloud, an ellipsoid or a plane.
- **Detected objects** as 3D boxes and labels and as boxes on camera images; those off screen stay as markers at its edge. A tap selects one.
- **A camera overlay** with the robot's view or the scene camera, which the robot opens when it has something to show.
- **The engine panel:** the robot's question, buttons and progress for the active task. Each tap and button press goes back to the robot.
- **Settings** for the projection, depth, detections, zoom and interface size, and a Connections section that shows what is connected.
- **The UI stream:** the Jetson streams its screen to browsers on the robot's network (phones, tablets and laptops), and one viewer at a time can drive it.

The robot drives RammpUI over Unreal's Remote Control API (HTTP 30010, WebSocket 30020) and sends its cameras over RMSS (TCP 30030). On the robot that is [rammp-ui-bridge](https://github.com/rammp-org/rammp-ui-bridge); at a desk, a recording replayed with [ramms-tools](https://github.com/rammp-org/ramms-tools).

## Guides

- [How it works](how_it_works.md): the pieces and how they connect: the bridge, Remote Control and RMSS, what is in `Map_UI` and the HUD, how the 3D view is drawn, and startup.
- [Building and packaging](building.md): prerequisites, cloning, the RTPS library, building in the editor and from the command line, packaging for Windows and the Jetson, the version, and releases.
- [Jetson](jetson.md): installing a package, the Vulkan loader, the bare X session, streaming the UI to browsers, the frame cap and scalability, and troubleshooting.
- [Replaying robot recordings](replaying_recordings.md): `ramms-bag` and `ramms-ui-bridge-test`, for working on the UI with real data at a desk or on the Jetson.
- [Arm controls](arm_controls.md): the optional home and gripper buttons, and how the robot receives and handles their `arm_control` events.
- [Extending](extending.md): where code belongs, changing a plugin, adding settings, robot functions and cameras, reacting to the UI, testing and style.

## Source

RammpUI is [rammp-org/rammp-ui](https://github.com/rammp-org/rammp-ui) on GitHub, where its [README](../README.md) has the quick start and the [releases](https://github.com/rammp-org/rammp-ui/releases) have packages for the Jetson and Windows. Most of RammpUI is in plugins, each in its own repository: the README's [plugin table](../README.md#plugins) lists them. [RammsUI's README](https://github.com/rammp-org/ramms-ui#readme) covers every widget, setting and projection.

The [RAMMS simulator](https://github.com/rammp-org/ramms-sim) simulates the same robot and shares these plugins.
