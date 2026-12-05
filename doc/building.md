# Building and packaging RammpUI

This page covers:
- [setting up](#prerequisites) and [cloning](#getting-the-code);
- [building and running in the editor](#building-and-running-in-the-editor);
- [packaging](#packaging) for Windows and the Jetson (Linux arm64);
- [the version](#the-version) a build reports;
- [making a release](#making-a-release).

Running a package on the Jetson, and streaming its screen, is in [Jetson](jetson.md).

## Prerequisites

- **Unreal Engine 5.8**, from the Epic Games Launcher or built from source. The
  scripts assume `C:\Program Files\Epic Games\UE_5.8`; pass `-EnginePath` for another
  location.
- **For Jetson packages**, the engine's **Linux ARM64** target platform (Launcher ›
  Unreal Engine › Library › 5.8 › Options › Target Platforms) and the matching
  [cross-compile toolchain](https://dev.epicgames.com/documentation/en-us/unreal-engine/linux-development-requirements-for-unreal-engine).
  Jetson packages are built on Windows; nothing is compiled on the Jetson.
- **Visual Studio 2022**, with *Game development with C++* (or Rider).
- **Git**, with access to GitHub over SSH: the submodules' URLs are `git@github.com:…`
  (see [Getting the code](#getting-the-code) for HTTPS).
- **PowerShell 5.1 or later** for the packaging scripts. It comes with Windows.
- **Python 3.10 or later**, optional, for [ramms-tools](https://github.com/rammp-org/ramms-tools)
  (replaying recordings, pushing test panels and objects).

## Getting the code

```bash
git clone --recurse-submodules git@github.com:rammp-org/rammp-ui.git
cd rammp-ui
```

Without SSH keys for GitHub, clone over HTTPS instead, and have git use HTTPS for the
submodules too (they are all public):

```bash
git config --global url."https://github.com/".insteadOf git@github.com:
git clone --recurse-submodules https://github.com/rammp-org/rammp-ui.git
cd rammp-ui
```

The plugins are submodules pinned to a commit. After pulling, run
`git submodule update --init --recursive` so they match. A build against the wrong
plugin commit is the usual cause of compile errors after a pull.

| Plugin | Repository |
|---|---|
| `Plugins/RammsUI` | [rammp-org/ramms-ui](https://github.com/rammp-org/ramms-ui) |
| `Plugins/RammsStreaming` | [rammp-org/ramms-streaming](https://github.com/rammp-org/ramms-streaming) |
| `Plugins/RammsCore` | [rammp-org/ramms-core](https://github.com/rammp-org/ramms-core) |
| `Plugins/RammsControl` | [rammp-org/ramms-control](https://github.com/rammp-org/ramms-control) |
| `Plugins/RammsAssets` | [rammp-org/ramms-assets](https://github.com/rammp-org/ramms-assets) |
| `Plugins/CameraCapture` | [finger563/unreal-camera-capture](https://github.com/finger563/unreal-camera-capture) |

## Building and running in the editor

Open `RammpUI.uproject` in UE 5.8. On first open the editor offers to build the
modules; say yes. To build from the command line instead (for example after
pulling, with the editor closed):

```powershell
& "C:\Program Files\Epic Games\UE_5.8\Engine\Build\BatchFiles\Build.bat" `
    RammpUIEditor Win64 Development -Project="$PWD\RammpUI.uproject" -WaitMutex
```

For an IDE, right-click `RammpUI.uproject` › *Generate Visual Studio project files*.
UE 5.8 writes `RammpUI.slnx`.

`Map_UI` opens by default. Press **Play**: the RMSS server starts on 30030, and the
editor's Remote Control server is already listening on 30010/30020. With nothing
connected, the UI shows the robot model and an empty scene. To see it with real data,
[replay a robot recording](replaying_recordings.md), or push test panels and objects
with `ramms-ui-bridge-test`.

> **Set the viewport to portrait.** The UI is designed for the Jetson's portrait
> touchscreen. In the editor, play in a *New Editor Window* at 540×960 or 1080×1920
> (Editor Preferences › Level Editor › Play › Game Viewport Settings).

## Packaging

Both scripts run `RunUAT BuildCookRun` (build, cook, stage, pak, archive) for one
configuration:
- **Development** keeps the console and the test commands (`ramms.UI.Tap`,
  `ramms.UI.TouchDrag`, …). Use it while testing.
- **Shipping** is optimized and has no console. Use it on the chair.

### Windows

```powershell
.\Scripts\BuildWindowsX86_64.ps1                     # Development, into Packaged\Windows
.\Scripts\BuildWindowsX86_64.ps1 -Config Shipping
```

Run `RammpUI.exe` in the package: `Packaged\Windows\RammpUI.exe` with the default
`-ArchiveDir`. (UAT archives into a folder named for the platform. When `-ArchiveDir`
is already that folder, as the defaults are, the package is directly in it; given
another folder, look for a `Windows` folder inside.) Add
`-windowed -ResX=540 -ResY=960` to get a portrait window on a desktop.

### Linux arm64 (Jetson)

```powershell
.\Scripts\BuildLinuxArm64.ps1                        # Development, into Packaged\LinuxArm64
.\Scripts\BuildLinuxArm64.ps1 -Config Shipping
```

| Parameter | Default | |
|---|---|---|
| `-EnginePath` | `C:\Program Files\Epic Games\UE_5.8` | The engine |
| `-Config` | `Development` | `Development` or `Shipping` |
| `-ArchiveDir` | `Packaged\LinuxArm64` | Where the package goes |
| `-NoClean` | off | Keep the engine plugins it copied (below), for debugging |

The script does more than package:

1. **Copies two engine plugins into the project.** The engine's `RemoteControl` and
   `WebSocketNetworking` plugins list their modules for Win64, Mac and Linux only, so
   UBT won't build them for LinuxArm64. The script copies both into `Plugins/`,
   strips each module's `PlatformAllowList`, and deletes the copies afterwards. They
   must never be committed; on Windows the engine's own copies are used.
2. **Records the version** ([below](#the-version)) and runs UAT.
3. **Edits the package's launch script**, `RammpUI-Arm64.sh`, for the Jetson:
   - a newer Vulkan loader first on `LD_LIBRARY_PATH`;
   - `XMODIFIERS=@im=none`, so GNOME's on-screen keyboard stays shut;
   - `-RCWebControlEnable` and `-norelativemousemode`.

   [Jetson](jetson.md#what-the-launch-script-does) explains each.
4. **Adds** `rammpui-x.sh`, to run without the desktop, and `rammpui-stream.sh` with
   `UIStream/`, to stream the screen to browsers. Both are written with LF line ends
   whatever your checkout has.

The package's Jetson settings live in `Config/LinuxArm64/`:
- a 24 fps cap and Medium scalability for GI, shadows, reflections, post-process and
  anti-aliasing (`LinuxArm64GameUserSettings.ini`);
- classic Vulkan render passes, which the Orin's driver needs
  (`LinuxArm64Engine.ini`);
- `bUseMouseForTouch=False` (`LinuxArm64Input.ini`).

## The version

Settings › About shows the build's `git describe --tags --always --long`, for example
`v0.3.0-0-g28db32d (Shipping)`: the last tag, the commits since it and the commit.

- **How it gets in:** `RammpUI.Build.cs` runs `git describe` when UBT evaluates the
  module's rules, and bakes the result in as `RAMMPUI_VERSION`.
- **When it updates:** UBT reruns the rules only when a file they list changes. The
  rules list the files under `.git` that a commit, checkout or fetch moves, and
  `Intermediate/RammpUIVersion.txt`.
- **After a local tag:** a tag made locally moves none of the files under `.git`, so
  the packaging scripts first run `Scripts/WriteVersionStamp.ps1`. It rewrites that
  file when the version changed. After tagging, run it yourself before building from
  an IDE.
- **Without git** (a source archive), the version is `unknown`.

## Making a release

Releases are on [GitHub](https://github.com/rammp-org/rammp-ui/releases). Each has
four packages: Development and Shipping, for the Jetson and Windows.

1. **Tag `main`:**

   ```bash
   git checkout main && git pull && git submodule update --init --recursive
   git tag v0.4.0 && git push origin v0.4.0
   ```

2. **Build all four** (the version stamp picks up the new tag). Each script writes to
   the same folder every time, so zip each package (step 3) before the next build of
   that platform replaces it:

   ```powershell
   .\Scripts\BuildLinuxArm64.ps1 -Config Shipping        # then zip Packaged\LinuxArm64
   .\Scripts\BuildWindowsX86_64.ps1 -Config Shipping     # then zip Packaged\Windows
   .\Scripts\BuildLinuxArm64.ps1                         # Development; zip
   .\Scripts\BuildWindowsX86_64.ps1                      # zip
   ```

   Check that Settings › About in each says the new tag.

3. **Zip each package** as `RammpUI-<tag>[-Shipping]-<LinuxArm64|Win64>.zip`.
   - **One configuration per zip.** Leave out the other configuration's binaries and
     the debug files (`*.debug`, `*.sym`, `*.pdb`).
   - **Keep the Linux files executable.** That is the launch scripts and
     `RammpUI/Binaries/LinuxArm64/RammpUI*`. A zip made on Windows stores no Unix
     permissions, so they unzip without execute permission. Zip on Linux or WSL with
     `chmod +x` first, or use a tool that stores Unix permissions. Otherwise
     [`chmod` them after unzipping](jetson.md#installing-a-package).

4. **Publish:**

   ```bash
   gh release create v0.4.0 --title v0.4.0 --notes-file notes.md RammpUI-v0.4.0-*.zip
   ```

   The notes list what changed since the last release, what each package is for, and
   anything a tester needs to know. [v0.3.0](https://github.com/rammp-org/rammp-ui/releases/tag/v0.3.0)
   is an example.

For a test build of a branch, make a draft release named after the branch and
commit (for example `test-main-28db32d`), with a `-LinuxArm64.zip`.
