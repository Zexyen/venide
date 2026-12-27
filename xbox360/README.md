# Armored Core V, Xbox 360 version (trial)

A trial of *Armored Core V* from its Xbox 360 version, on
[ReXGlue](https://github.com/rexglue/rexglue-sdk) v0.16.0. It decides whether
Venide moves off the PS3 version. The PS3 build does not use anything here.

You need your own dump of the disc, and preferably Title Update 1. The dump, the
code generated from it and your saves stay out of git.

## Build

Needs Clang 20 or newer (22 on Windows), CMake 3.25 and Ninja. These commands are for
Linux. On Windows use the `win-amd64` presets and folders.

```sh
# 1. Get the SDK. A normal clone skips it, as it is over 500 MB.
git submodule update --init --recursive --checkout --depth 1 xbox360/rexglue-sdk
cd xbox360/acv

# 2. Build the tool that reads the disc (the game is skipped until step 4).
cmake --preset linux-amd64
cmake --build --preset linux-amd64-release --target rexglue
rexglue=../rexglue-sdk/out/linux-amd64/Release/rexglue

# 3. Extract the disc. For the title update, put its default.xexp beside default.xex.
$rexglue vfs dump /path/to/acv.iso assets
$rexglue vfs dump /path/to/title-update /tmp/acv-tu
cp /tmp/acv-tu/default.xexp assets/

# 4. Recompile and build the game.
cmake --preset linux-amd64
cmake --build --preset linux-amd64-release

# 5. Run it. Saves go to save/, so deleting the build keeps them.
./out/build/linux-amd64/Release/acv --title.game_root=assets --app.user_root=$PWD/save
```

If step 4 stops with `UnresolvedCall`, add the addresses that it lists to
`[entrypoint.functions]` in `acv/acv_manifest.toml` and build again.

The build does not notice a title update that is added or removed later: delete
`acv/generated/` and build again.

## Settings

`acv/src/main.cpp` changes three defaults. The first two come from Xenia's reports on
[ACV](https://github.com/xenia-project/game-compatibility/issues/280) and
[Verdict Day](https://github.com/xenia-canary/game-compatibility/issues/1277):

- `runtime.protect_zero=false`: the game crashes without it.
- `gpu.xenos.readback_resolve=some`: ACs are reported black without readback. This mode alone
  still mixes up the paint of AC parts, so `acv/src/acv_hooks.cpp` switches to the exact
  `full` mode while the game paints a part. `full` all the time drops the prologue street
  from about 130 to 33-39 fps. A mode set by hand turns the switching off.
- `apu.max_queued_frames=12`: room for a sound device with a big buffer. It adds about 20 ms of
  sound delay. If the sound has gaps, try 24.

`acv/src/acv_hooks.cpp` also spaces out the audio callback, because voice lines lasted up to
8 times too long on a sound device with a buffer of 1024 samples or more. It also fixes a hang
when a movie opens or is skipped.

## When to switch

Go to the prologue street (`m0299`), then play one full mission. Switch if all three hold:

1. ACs have their paint and textures, without a big slowdown.
2. The street runs above 69 fps at 720p with `--gpu.vsync=false`. F3 shows the
   rate. 69 is the PS3 build's result, on a Ryzen 7 7800X3D and RX 9070 XT.
3. The mission finishes without a crash.
