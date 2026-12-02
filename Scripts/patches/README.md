# Patches to engine plugins

`Scripts/BuildLinuxArm64.ps1` copies two of UE 5.8's plugins, RemoteControl and WebSocketNetworking, into `Plugins/` to build
them for LinuxArm64 (README, *Linux ARM64*). Once it has stripped their `PlatformAllowList`, it applies every `*.patch` in
`Scripts/patches/<Plugin>/` to that copy, in name order (`Install-PluginPatches`, with `git apply`). The engine install is never
changed, and the copy goes when the build ends unless `-NoClean` keeps it. A patch already in a kept copy is skipped; one that no
longer applies stops the script before UAT runs, because the engine's plugin has changed under it.

## RemoteControl

### `0001-property-watchers-resolve-each-check.patch`

A packaged build learns that an exposed property changed only from the preset's property watchers, which compare the value every
few frames (`RemoteControl.FramesBetweenPropertyWatch`). The editor, and `-game` on the editor binary, learn of it from
`OnObjectPropertyChanged` as well. In the LinuxArm64 package the watcher on RCPS's `UIEventsJson` caught the first change after
launch and then no other, so the bridge's `preset.register` subscription got one `PresetFieldsChanged` and nothing after, while
reading the property through the preset showed it changing. The patch:

- resolves the watched field against the object bound now at every check (stock code resolves once and, outside the editor, reads
  that memory from then on);
- checks when the frame counter is at or past the interval, not only when it equals it, so an interval of 1 (or one lowered while
  running) still checks;
- logs, at `Verbose` on `LogRemoteControl`, each watcher's creation, each change it sees, a change of the memory it reads, and every
  10 s its checks, changes and hashes of the value last seen and the value now. The WebSocket handler logs each change it is told
  of, and a preset it cannot find.

RammsUI no longer depends on the watchers: `URammsBridgeSubsystem::NotifyPropertyChanged` tells the presets of a change itself in a
game build. That hides whether the watcher works, so to test the patch turn RammsUI's route off for the run:

```bash
./RammpUI-Arm64.sh -LogCmds="LogRemoteControl Verbose" -ExecCmds="Ramms.Bridge.PresetNotifyRoute 0"
```

Subscribe (the bridge in notify mode, or any `preset.register` client), make a few UI events, then:

```bash
grep -nE "Watcher:|WebSocket:" RammpUI/Saved/Logs/RammpUI.log
```

- A `Watcher: 'UIEvents Json' changed` line and a `WebSocket: ... changed` line per event: the watcher works, and each event reaches
  the subscriber.
- The summaries (`in 10 s: N checks, 0 changes ... value hash last seen X, now Y`): checks stopped if N is 0; the compare is wrong
  if X and Y differ while changes stay 0; the watcher reads a value that never moves if X equals Y while the UI's events go on.
- `Watcher: ... reads ... at <address>` more than once: the bound object or the memory under it moved, which stock code missed.

`Ramms.Bridge.PresetNotifyRoute` (RammsUI): `-1` default (the editor event in an editor build, the presets directly in a game
build), `0` nothing (Remote Control's watchers alone), `1` directly, `2` the editor event.

## Making a patch again

1. Copy the files to change from the engine's plugin into `a/` and `b/`, keeping their paths from the plugin's root
   (`a/Source/RemoteControl/Private/RemoteControlPreset.cpp`).
2. Edit `b/`; mark each change `RAMMS patch`.
3. `git diff --no-index --no-prefix a b > Scripts/patches/<Plugin>/NNNN-what-it-does.patch`, then put a description above the
   first `diff --git` line (`git apply` skips it).
4. Check it: copy the engine's plugin to `Plugins/<Plugin>` and run
   `git apply --ignore-whitespace --whitespace=nowarn -p1 --directory=Plugins/<Plugin> <patch>`; build; delete the copy.
