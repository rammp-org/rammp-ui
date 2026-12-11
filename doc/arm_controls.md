# Arm controls

Two optional buttons at the bottom of the 3D view let the operator ask the robot to **home the arm** or **open or close the gripper**. The UI never moves the arm itself. A tap sends an `arm_control` event to the robot, on the same `UIEventsJson` channel the bridge already reads taps from, and the robot decides what to do with it.

![The arm buttons between the view and zoom buttons, on the light and dark backgrounds](images/arm-controls.jpg)

| Button | Icon | `action` in the event | What the robot should do |
|---|---|---|---|
| Home | a house | `"home_arm"` | Move the arm to its home pose |
| Gripper | a gripper holding a ball | `"toggle_gripper"` | Open the gripper if it is closed, and close it if it is open |

## Turning them on

The buttons are **off by default**. To turn them on:
- **In the UI:** open Settings (the gear) and turn on **Robot arm › Arm controls**. The setting is saved.
- **Without the UI** (on the Jetson, say): with the UI closed, put the following in `~/.config/Epic/RammpUI/Saved/Config/LinuxArm64/GameUserSettings.ini`, then start the UI. On Windows the file is `RammpUI\Saved\Config\Windows\GameUserSettings.ini`. Don't edit it while the UI is running: the UI rewrites the file when it quits, which would drop your change.

  ```ini
  [/Script/RammsUI.RammsUserSettings]
  bShowArmControls=True
  ```

- **From a Blueprint or Python:** call `URammsSettingsSubsystem::SetShowArmControls(true)`. `Settings.ShowArmControls` in the property store mirrors the setting.

The buttons sit between the view button (bottom left) and the zoom button (bottom right):
- They rise above the engine panel while it is up, as those two buttons do.
- They step aside while the view button's card is open.
- Each button lights up blue for a moment when tapped, so the operator can see the tap went through.

## The event

Every tap adds one event to the receiver's `UIEventsJson` property:

```json
{"event_type": "arm_control", "action": "home_arm", "seq": 41}
{"event_type": "arm_control", "action": "toggle_gripper", "seq": 42}
```

- **`event_type`** is always `"arm_control"`. This is how you tell these events from `object_tapped` and `button_press`.
- **`action`** says which button was tapped (see the table above). Treat any other value as unknown and ignore it: a project can send actions of its own through `URammsBridgeSubsystem::PostArmControl`.
- **`seq`** is the same counter every UI event uses. It goes up by one for each event, whatever its type.

One tap gives exactly one event. The UI keeps no arm or gripper state, so it sends the same `toggle_gripper` whether the gripper is open or closed. Two quick taps give two events.

`UIEventsJson` holds the UI's last 16 events of every type, not just the newest:

```json
{"latest_seq": 42, "events": [
  {"event_type": "object_tapped", "instance_id": "cup_1", "stream_id": "camera/scene/color", "seq": 40},
  {"event_type": "arm_control", "action": "home_arm", "seq": 41},
  {"event_type": "arm_control", "action": "toggle_gripper", "seq": 42}
]}
```

Handle each `seq` once. Keep the highest `seq` you have handled, and act only on events above it. If `latest_seq` goes down, the UI has restarted, so take everything it holds as new.

## Receiving it

### In rammp-ui-bridge

The bridge already subscribes to `UIEventsJson`. `UnrealRemoteWebsocket._on_ui_events_value` checks the `seq` of each new event, then hands each one, as JSON, to `UIBridgeNode._on_ue_user_input`. Today that method accepts only `select_object`, `object_tapped` and `button_press`. It logs any other type and drops it, so until it is taught this one, an `arm_control` event shows up only as this line in the log:

```
ignoring UserInput with unknown cmd: 'arm_control'
```

To handle it, catch the event before that check and pass it on. For example, publish the action on a topic for whoever owns the arm:

```python
cmd = command.get("event_type", command.get("cmd"))
if cmd == "arm_control":
    action = command.get("action", "")
    if action in ("home_arm", "toggle_gripper"):
        self._arm_control_pub.publish(String(data=action))  # or call the arm's action server
    else:
        self.get_logger().warning(f"ignoring arm_control with unknown action: {action!r}")
    return
```

An arm button is not a panel button. It should not end a `RequestUserInput` goal, and it works whether or not a goal is active.

### Any other Remote Control client

1. **Connect** to the UI's Remote Control WebSocket on port 30020.
2. **Register** for the preset's changes:

   ```json
   {"MessageName": "preset.register", "Parameters": {"PresetName": "RCPS"}}
   ```

   The robot's bridge uses `RCPS`. `RCP_RammsBridge` exposes the same property.
3. **Listen for changes.** Each change arrives as a `PresetFieldsChanged` message. The `ChangedFields` entry whose property is `UIEventsJson` carries the whole `{"latest_seq", "events"}` JSON above as its `PropertyValue`. The label is `UIEvents Json`, but labels can be renamed in the preset, so match the C++ name `UIEventsJson` (its `UnderlyingProperty.Name`). Several taps close together can arrive in one message, which is why the property holds the recent events and each event has a `seq`.

A client that would rather poll can call the receiver's `PollUIEvents(SinceSequence)`. It returns `LatestSequence` and the events since `SinceSequence`, one JSON string each. `GET /remote/preset/RCPS/property/UIEvents Json` on port 30010 returns the property's current value.

## Trying it

- **In the editor or a Windows build:** turn on Arm controls, then tap or click the buttons. Each event is written to the UI's log as `[Bridge] UI event: {...}`, with all of `UIEventsJson`.
- **On the Jetson:** run the test build, turn on Arm controls in Settings, and tap the buttons on the screen or in the streamed page at `http://<jetson>:8080/`. The bridge's log shows each event, as above.
- **In tests:** `URammsSettingsSubsystem::GetArmButtons()` returns the widget. Its `SimulateTap("home_arm")` and `SimulateTap("toggle_gripper")` send the same events a tap does.
