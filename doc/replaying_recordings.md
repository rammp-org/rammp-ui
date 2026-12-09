# Replaying robot recordings

You don't need the robot to work on RammpUI. Two tools in
[ramms-tools](https://github.com/rammp-org/ramms-tools) stand in for it, through the
same interfaces the robot uses: RMSS for the cameras, and Remote Control
(`RCP_RammsBridge`) for everything else.

| Tool | What it sends |
|---|---|
| **`ramms-bag`** | A ROS 2 bag recorded on the robot: its cameras, tracked objects and arm joints, at the bag's own timing. |
| **`ramms-ui-bridge-test`** | Scripted panels, objects, camera-overlay opens and closes, and synthetic frames. It also shows the UI events coming back. Use it for one surface at a time. |

Neither needs ROS. A bag's `.db3` or `.mcap` files are read directly.

```bash
pip install 'ramms-tools[bag] @ git+https://github.com/rammp-org/ramms-tools.git'   # [bag]: compressed images, MCAP chunks, mount YAML
```

## Playing a bag

1. **Start the UI.** Press **Play** on `Map_UI` in the editor, or run a package.
2. **Check what the bag holds:**

   ```bash
   ramms-bag info path/to/bag            # topics, cameras, tracked objects, and what a replay will show
   ```

3. **Play it:**

   ```bash
   ramms-bag play path/to/bag --start 25 --end 45          # cameras, objects, joints
   ramms-bag play path/to/bag --loop                       # over and over
   ramms-bag play path/to/bag --overlay segmentation       # the segmenter's masks and boxes in the camera overlay
   ramms-bag play path/to/bag --positions derived          # 2D only, as the bridge sends; the UI derives 3D from depth
   ramms-bag play path/to/bag --positions derived --verify # the same, then check where the 3D markers landed (editor only)
   ```

   `--verify` reads the scene back through UE's Python, so it needs the editor:
   **Play** (PIE), or the editor binary run with `-game`. A package has no Python, so
   with a Development or Shipping package leave `--verify` off and check the markers
   by eye.

A bag is a rosbag2 directory (`metadata.yaml` plus `.db3` or `.mcap` files); extract
a zipped one first. When the replay ends, or on Ctrl-C, the UI is put back:
detections cleared, the camera overlay closed and the joints restored.

| In the UI | From the bag |
|---|---|
| The 3D view: the scene camera's depth as a 3D surface or points | `/scene_camera/color/image_raw` and `/scene_camera/depth/image_rect_raw`, with their intrinsics and the camera's pose from TF |
| 3D boxes and labels (`RammsDetectionWorldMarkers` on `Map_UI`'s `RammsStreamReceiver`, `RammsDetectionWorldLabels` in `W_RAMMS_UI`); POIs for objects without a 3D pose | The tracker's objects (`/perception/object_detections`), with their age since the segmenter last saw them |
| The camera overlay's **Robot view** (`engine/overlay`, its depth and segmentation streams) | The wrist camera, or with `--overlay segmentation` the segmenter's masks and boxes |
| The camera overlay's **Scene camera** | The scene camera, with each object's 2D box |
| The robot model's arm | `/joint_states` |
| The fisheyes, in **Ellipsoid** or **Plane** projection | `/fisheye_*/image_raw/compressed` with their `camera_info`. `--camera-mounts` gives poses that the bag's TF lacks. |

The full walkthrough, every option and what each error means are in ramms-tools'
[Replaying robot bags](https://github.com/rammp-org/ramms-tools/blob/main/docs/replaying-bags.md#running-a-bag-through-rammpui-step-by-step)
guide.

## On the Jetson

Remote Control's HTTP server listens on `localhost` only, so run `ramms-bag` on the
Jetson itself, against the running app:

```bash
ramms-bag play ~/bags/my_bag --loop
```

Then watch the result on the touchscreen, or from another machine through the
[UI stream](jetson.md#streaming-the-ui-to-other-devices).

## Pushing one surface at a time

```bash
ramms-ui-bridge-test discover                            # what the preset exposes, and the live stream ids
ramms-ui-bridge-test panel --scenario selection          # a panel with three buttons
ramms-ui-bridge-test panel --scenario progress --pct 60  # a task in progress
ramms-ui-bridge-test objects --select bowl_2             # sample objects, one selected
ramms-ui-bridge-test camera open                         # the camera overlay
ramms-ui-bridge-test events --follow                     # taps and button presses coming back
```

`ramms-ui-bridge-test --help` lists every scenario. ramms-tools'
[Testing the bridge interfaces](https://github.com/rammp-org/ramms-tools/blob/main/docs/ui-bridge-test.md)
guide says what each one should look like.
