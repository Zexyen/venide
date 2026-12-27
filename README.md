# VENIDE

<p align="center">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="docs/brand/logo/venide-logo-dark.svg">
    <img src="docs/brand/logo/venide-logo-light.svg" alt="VENIDE" width="420">
  </picture>
</p>

A native PC static recompilation of *Armored Core V*, made from the Xbox 360 version and built on
[ReXGlue](https://github.com/rexglue/rexglue-sdk). *Armored Core: Verdict Day* is planned.

Part of the [**Nest Program**](https://github.com/Zexyen/NEST) alongside
[Phobos](https://github.com/Zexyen/Phobos), [Deimos](https://github.com/Zexyen/Deimos),
and [Layered](https://github.com/Zexyen/Layered).

> **Bring your own game.** This repository holds no game code, assets, disc dumps or keys.
> You need your own legally dumped copy of the game.

## Status

Early work in progress. There is no download of this version yet, you build it yourself.

- **Works:** menus, saves, movies, sound, and the prologue and Story Mission 00 from start to
  finish, at 30 fps in missions.
- **Tested on:** Linux with an AMD RX 9070 XT, and the USA disc with Title Update 3. The
  two missions were finished without the update, and not played through again with it.
- **Not tested yet:** Windows, discs of other regions, most missions, custom paint and emblems,
  online play.
- **Known problems:** the game crashed once while loading and the cause is not known. Sound has gaps
  on sound devices with a buffer of 4096 samples or more.

### Looking for the PS3 version?

Venide started from the PS3 version. That code is in the read-only
[`PS3-Prototype`](https://github.com/Zexyen/venide/tree/PS3-Prototype) branch, and
[v0.1.0 and v0.2-beta1](https://github.com/Zexyen/venide/releases) are builds of it.

## Build

You need Clang 20 or newer (22 on Windows), CMake 3.25, Ninja, a dump of your Xbox 360 disc, and
Title Update 3 (version 1.03) for it. An update only fits the disc it was made for: the one for the
USA disc has title ID `4E4D084F` and media ID `320FF4C0`. These commands are for Linux. On Windows
use the `win-amd64` presets and folders.

```sh
# 1. Get the code, then the SDK. A normal clone skips the SDK, as it is over 500 MB.
git clone https://github.com/Zexyen/venide.git
cd venide
git submodule update --init --recursive --checkout --depth 1 xbox360/rexglue-sdk
cd xbox360/acv

# 2. Build the tool that reads the disc (the game is skipped until step 4).
cmake --preset linux-amd64
cmake --build --preset linux-amd64-release --target rexglue
rexglue=../rexglue-sdk/out/linux-amd64/Release/rexglue

# 3. Extract the disc and the update (the file itself, not a zip of it).
$rexglue vfs dump /path/to/acv.iso assets
$rexglue vfs dump /path/to/title-update update
cp update/default.xexp assets/

# 4. Recompile and build the game.
cmake --preset linux-amd64
cmake --build --preset linux-amd64-release

# 5. Run it. Saves and settings go to save/, so deleting the build keeps them.
./out/build/linux-amd64/Release/acv
```

This opens the Affogato Launcher, where you change the settings and start the game. To play with a
keyboard, turn on **Settings > Controls > Keyboard as controller** first.

If step 4 stops with `UnresolvedCall`, add the addresses that it lists to
`[entrypoint.functions]` in `xbox360/acv/acv_manifest.toml` and build again.

If you built Venide before it needed the update, delete `xbox360/acv/generated/` before step 4. The
build does not notice an update that is added later.

## Settings

### Affogato

The launcher and the panel that **F9** opens in the game have the same settings: display, audio,
controls and language. Both work with a controller, the keyboard and the mouse. A change is saved at
once to `xbox360/acv/save/acv.toml`.

- A setting shown in amber waits for a restart. The launcher restarts the game when you start it, and
  the panel has a button for it.
- Language and sound buffer can only be changed in the launcher.
- The game does not pause while the panel is open, but your AC gets no input.
- With **Mouse view** on, the panel takes the keyboard and mouse, not the controller.

`--no-launcher` starts the game at once. All other ReXGlue settings are in the F4 menu, where you must
choose **Save to config**, or on the command line, such as `--gpu.resolution_scale_x=3`. The command
line wins over the saved settings.

### Resolution

The game draws at 1280x720. **Render resolution** makes it sharper.

| Setting | Resolution | Speed in AC Test on an RX 9070 XT | Video memory |
| --- | --- | --- | --- |
| 1440p | 2560x1440 | 30 fps, about 60% load | about 3.5 GB |
| 4K | 3840x2160 | 30 fps, about 85% load | about 5 GB |
| 5K | 5120x2880 | 21 fps, too slow | about 9 GB |

From 4K on, ACs are black without `xbox360/patches/rexglue-scaled-readback.patch`. The build applies
the patches in that folder to the SDK.

### Defaults

`xbox360/acv/src/main.cpp` changes three ReXGlue defaults. The first two come from Xenia's reports
on [ACV](https://github.com/xenia-project/game-compatibility/issues/280) and
[Verdict Day](https://github.com/xenia-canary/game-compatibility/issues/1277):

- `runtime.protect_zero=false`: the game crashes without it.
- `gpu.xenos.readback_resolve=some`: ACs are reported black without readback. This mode alone
  still mixes up the paint of AC parts, so `acv_hooks.cpp` switches to the exact `full` mode while
  the game paints a part. `full` all the time drops the prologue street from about 130 to 33-39 fps
  with the frame limits off. A mode set by hand turns the switching off.
- `apu.max_queued_frames=12`: room for a sound device with a big buffer. It adds about 20 ms of
  sound delay. If the sound has gaps, try 24.

`xbox360/acv/src/acv_hooks.cpp` also spaces out the audio callback, because voice lines lasted up to
8 times too long on a sound device with a buffer of 1024 samples or more. It also fixes a hang when a
movie opens or is skipped.

## Layout

```text
xbox360/
  acv/              Armored Core V: build files, defaults (main.cpp), fixes (acv_hooks.cpp), and the
                    launcher and F9 panel (affogato.cpp)
  patches/          Fixes for the SDK, applied by the build
  rexglue-sdk/      ReXGlue SDK v0.16.0 (submodule)
docs/brand/         VENIDE logo, mark and icon set
```

The extracted disc (`xbox360/acv/assets/`) and update (`xbox360/acv/update/`), the code generated
from them (`xbox360/acv/generated/`), saves and builds are gitignored and never committed.
