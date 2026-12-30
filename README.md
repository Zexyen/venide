# VENIDE

<p align="center">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="docs/brand/logo/venide-logo-dark.svg">
    <img src="docs/brand/logo/venide-logo-light.svg" alt="VENIDE" width="420">
  </picture>
</p>

A native PC static recompilation of *Armored Core V* and *Armored Core: Verdict Day*, made from the
Xbox 360 versions and built on [ReXGlue](https://github.com/rexglue/rexglue-sdk).

Part of the [**Nest Program**](https://github.com/Zexyen/NEST) alongside
[Phobos](https://github.com/Zexyen/Phobos), [Deimos](https://github.com/Zexyen/Deimos),
and [Layered](https://github.com/Zexyen/Layered).

> **Bring your own game.** This repository holds no game code, assets, disc dumps or keys.
> You need your own legally dumped copy of the game.

## Status

Early work in progress. [Downloads](https://github.com/Zexyen/venide/releases) for Windows and Linux are set up as
[README.txt](xbox360/release/README.txt) says, or you can [build it yourself](#build). Releases
after v0.3.1 have both games in one download.

### Armored Core V

- **Works:** menus, saves, movies, sound, and the prologue and Story Mission 00 from start to
  finish at 30 fps. Higher frame rates, ultrawide pictures, and keyboard and mouse.
- **Tested on:** Linux with an AMD RX 9070 XT, and the USA disc with Title Update 3. The
  two missions were finished without the update, and not played through again with it.
- **Tested less:** higher frame rates and ultrawide, only in the menus, AC Test and the first part of
  Story Mission 01.
- **Windows:** only the launcher and the title screen, in Wine and not on a Windows PC.
- **Not tested yet:** discs of other regions, most missions, custom paint and emblems,
  online play.
- **Known problems:** the game crashed once while loading and the cause is not known. Sound has gaps
  on sound devices with a buffer of 4096 samples or more.

### Armored Core: Verdict Day

- **Works:** menus, a new save, import of an Armored Core V save, movies, the workshop and paint, the
  tutorial, and the start of Mission 01. Higher frame rates, ultrawide pictures, and keyboard and mouse.
- **Tested on:** Linux with an AMD RX 9070 XT, and the World disc (En, Fr, De, Es, It) with Title
  Update 1. Walking, turning, boosting and jumping have the same speed at 30, 120 and without a limit.
- **Not tested yet:** sound, a mission from start to finish, sniper mode, Windows, online play.
- **Known problems:** some code that counts frames was not found, such as the recoil of the AC. It may
  run too fast above 30 fps.

### Looking for the PS3 version?

Venide started from the PS3 version. That code is in the read-only
[`PS3-Prototype`](https://github.com/Zexyen/venide/tree/PS3-Prototype) branch, and
[v0.1.0 and v0.2-beta1](https://github.com/Zexyen/venide/releases) are builds of it.

## Build

You need Clang 20 or newer (22 on Windows), CMake 3.25, Ninja, a dump of your Xbox 360 disc, and the
title update for it. An update only fits the disc it was made for:

| Game | Folder | Update | Title ID | Media ID |
| --- | --- | --- | --- | --- |
| Armored Core V, USA | `xbox360/acv` | Title Update 3 (version 1.03) | `4E4D084F` | `320FF4C0` |
| Verdict Day, World (En, Fr, De, Es, It) | `xbox360/acvd` | Title Update 1 (version 1.01) | `4E4D0864` | `1307F51A` |

These commands are for Armored Core V on Linux. For Verdict Day, write `acvd` in place of `acv`. On
Windows use the `win-amd64` presets and folders.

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

This opens the Affogato Launcher, where you change the settings and start the game. A controller works
at once, and so do the keyboard and mouse, see [Keyboard and mouse](#keyboard-and-mouse).

If step 4 stops with `UnresolvedCall`, add the addresses that it lists to
`[entrypoint.functions]` in `acv_manifest.toml` or `acvd_manifest.toml` and build again.

If you built Venide before it needed the update, delete `xbox360/acv/generated/` before step 4. The
build does not notice an update that is added later.

## Settings

### Affogato

The launcher and the panel that **F9** opens in the game have the same settings: display, audio,
controls and language. Both work with a controller, the keyboard and the mouse. A change is saved at
once to `xbox360/acv/save/acv.toml`, or `xbox360/acvd/save/acvd.toml` for Verdict Day.

- A setting shown in amber waits for a restart. The launcher restarts the game when you start it, and
  the panel has a button for it.
- **Quit game** in the panel closes the game. Progress since the last save is lost.
- Language and sound buffer can only be changed in the launcher.
- The game does not pause while the panel is open, but your AC gets no input.

The launcher of a download also changes between the two games, which have their own settings. If the
game files or the update are missing, it asks for your disc image and title update and copies them.
`--acv` and `--acvd` start a game at once, from `acv`, `acvd` or the AppImage. In your own build the
two programs are in different folders, so each one only starts its own game. `--no-launcher` does that
too, for either program.

All other ReXGlue settings are in the F4 menu, where you must choose **Save to config**, or on the
command line, such as `--gpu.resolution_scale_x=3`. The command line wins over the saved settings.

### Keyboard and mouse

The mouse turns the AC and its view directly, by the same angle at every frame rate. **Mouse look**,
**Mouse speed** and **Mouse up and down** in the Controls tab change it. The pointer is free in menus.

| Key | Button | In a mission | In menus |
| --- | --- | --- | --- |
| W A S D | Left stick | Move | Choose |
| Mouse, or I J K L | Right stick | Turn and look | |
| Left mouse button | RT | Right arm weapon, scan | |
| Right mouse button | LT | Left arm weapon, spot | |
| Space, Enter | A | Jump, boost drive | Confirm, start on the title screen |
| Left Shift | X | High boost, boost charge | |
| Left Ctrl | Left stick press | Glide boost | |
| Q | LB | Boost on or off | Tab to the left |
| E | RB | Shoulder unit | Tab to the right |
| F | Y | Bay shift, Ultimate Weapon | |
| R, Backspace | B | Recon unit | Back |
| V, middle mouse button | Right stick press | Scan mode | |
| Arrows | D-pad | Down: purge arm unit, left: buzzer, right: text chat | Choose |
| Escape | Start | Pause | Button guide |
| Tab | Back | | |

These are the buttons of the game's own default layout. To change a key, press F4, open `hid`, click
**Rebind**, press the key and choose **Save to config**. Shift and Ctrl on their own only work as
text, such as `keybind_x = "LShift"` under `[hid]` in `acv.toml`. Remove a line there to get its key
above back.

### Frame rate

The console shows 30 frames per second in missions. **Frame rate** raises this, up to no limit at
all, and the game keeps its speed. VSync also limits it to the rate of your screen. 30 leaves the
timing of the console as it is.

`frame_rate_sites.h` of each game holds the places where it counts frames instead of time. If something
runs too fast or too slow above 30, please report it.

### Ultrawide

**Aspect ratio** shows more to the left and right in missions in 21:9 or 32:9, with the HUD in the
middle. Menus and movies stay 16:9. Other shapes up to 4:1 work as text, such as
`--acv.aspect_ratio=24:10`. Settings start with `acv` in both games.

### Resolution

The game draws at 1280x720. **Render resolution** makes it sharper.

| Setting | Resolution | Speed in AC Test without limits | Video memory |
| --- | --- | --- | --- |
| 720p | 1280x720 | about 250 fps | about 1 GB |
| 1440p | 2560x1440 | about 255 fps | about 3.5 GB |
| 4K | 3840x2160 | about 200 fps | about 6 GB |
| 5K | 5120x2880 | about 110 fps | full on a 16 GB card |

Measured on Linux with an RX 9070 XT and a Ryzen 7 7800X3D.

The SDK comes from [our fork](https://github.com/Zexyen/rexglue-sdk/tree/venide): v0.16.0 with three
commits on top. They change only the Vulkan code:

- Read back scaled images above 4 GB: from 4K on, ACs are black without it.
- Skip copies that nothing reads: about 15% more frames at 4K.
- Write rendered images straight into the textures that the game reads, from 1440p on. Loading them
  again took 40% of the GPU time at 4K. The copy to guest memory took another 35%, so it is made
  later, and only if something reads it.

### Defaults

`xbox360/common/src/app.h` changes four ReXGlue defaults. The first two come from Xenia's reports
on [ACV](https://github.com/xenia-project/game-compatibility/issues/280) and
[Verdict Day](https://github.com/xenia-canary/game-compatibility/issues/1277):

- `runtime.protect_zero=false`: the game crashes without it.
- `gpu.xenos.readback_resolve=some`: ACs are reported black without readback. This mode alone
  still mixes up the paint of AC parts, so `hooks.cpp` switches to the exact `full` mode while
  the game paints a part. Shaders are also compiled at once during that time, because a skipped draw
  leaves the part black. `full` all the time drops the prologue street from about 130 to 33-39 fps
  with the frame limits off. A mode set by hand turns the switching off.
- `gpu.xenos.clear_memory_page_state=false`: the SDK default sends all memory in use to the GPU again
  in every frame, which costs a third of the frame rate. If a picture shows old or wrong textures,
  try `true`.
- `apu.max_queued_frames=12`: room for a sound device with a big buffer. It adds about 20 ms of
  sound delay. If the sound has gaps, try 24.

`xbox360/common/src/hooks.cpp` also spaces out the audio callback, because voice lines lasted up to
8 times too long on a sound device with a buffer of 1024 samples or more. It also fixes a hang when a
movie opens or is skipped, and lets the draw thread sleep while it waits for the display. Without that
it keeps a whole CPU core busy.

## Layout

```text
xbox360/
  common/           What both games share: the build (game.cmake), defaults (app.h), fixes (hooks.cpp),
                    the launcher and F9 panel (affogato.cpp), frame rate (frame_rate.cpp), keyboard
                    and mouse (mouse_look.cpp), and ultrawide (wide_screen.cpp)
  acv/              Armored Core V: its manifest, and the addresses for common/ (game.h, *_sites.h)
  acvd/             Armored Core: Verdict Day, the same files
  release/          Builds the downloads (release.sh)
  rexglue-sdk/      ReXGlue SDK v0.16.0 with our fixes (submodule)
docs/brand/         VENIDE logo, mark and icon set
```

The extracted disc (`assets/`) and update (`update/`) of each game, the code generated from them
(`generated/`), saves and builds are gitignored and never committed.
