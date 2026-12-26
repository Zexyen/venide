# VENIDE

<p align="center">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="docs/brand/logo/venide-logo-dark.svg">
    <img src="docs/brand/logo/venide-logo-light.svg" alt="VENIDE" width="420">
  </picture>
</p>

<p>
  <a href="https://github.com/Zexyen/NEST"><img alt="Launch with NEST" src="https://img.shields.io/badge/NEST-Armored_Core_Launcher-18181b?style=for-the-badge" height="48"></a>
</p>

A shared native PC static recompilation project for *Armored Core V* (PS3,
NTSC-U, `BLUS30516`) and *Armored Core: Verdict Day* (PS3, NTSC-U,
`BLUS31194`), built on [sp00nznet/ps3recomp](https://github.com/sp00nznet/ps3recomp).

> **Bring your own game.** This repository holds no game code, assets, disc
> dumps, keys, or Sony SDK code. Release downloads hold the game's program
> translated to native code, and no assets or PS3 firmware. Either way you need
> your own legally dumped copy of the game(s).

## Architecture

Part of the [**Nest Program**](https://github.com/Zexyen/NEST) alongside
[Phobos](https://github.com/Zexyen/Phobos), [Deimos](https://github.com/Zexyen/Deimos),
and [Layered](https://github.com/Zexyen/Layered).

Because *Armored Core V* and *Verdict Day* share FromSoftware's **Dantelion2**
engine, 98.5% of their PS3 firmware imports, 64/65 LV2 syscalls, and the exact
same FMOD Ex / Edge Zlib / `cellSail` middleware stack — while weighing ~47k–48k
PPU functions each — Venide uses a **single shared repository** that produces
**two per-game executables** (`venide-acv` and `venide-acvd`) plus a unified
launcher (`venide`).

Full binary, import, syscall, and SPU comparison: [docs/FINDINGS.md](docs/FINDINGS.md).

## Layout

```text
assets/               Application icon (`icon.svg`, `icon.png`, `icon.ico`) and launcher mark
engine/               sp00nznet/ps3recomp submodule (runtime, lifters, RSX/SPU)
launcher/             Affogato Launcher (affogato.py, settings.json, ui/, tests)
cmake/
  VenideGame.cmake    Reusable CMake helper for per-game ps3recomp targets
  PortExtensions.cmake Optional build extensions hook
port/
  common/             Shared runner, guest VM arena, Dantelion2/HLE overrides
  launcher/           Unified `venide` launcher dispatching acv / acvd
  acv/                Armored Core V (BLUS30516) hooks & overrides
  acvd/               Armored Core: Verdict Day (BLUS31194) hooks, DLC & overrides
  release/            README.txt packaged with releases
games/
  acv/                game.json & config.toml for Armored Core V
  acvd/               game.json & config.toml for Armored Core: Verdict Day
scripts/
  build_venide.py     End-to-end decrypt -> analyze -> lift -> build -> run
  release.py          Releases: container build -> AppImage, or a Windows .zip (needs Docker)
packaging/linux/      The release build container
xbox360/              Trial of the Xbox 360 version on ReXGlue (xbox360/README.md)
docs/
  FINDINGS.md         Verified ELF, NID, syscall, SPU, and asset comparison
  brand/              Nest Program VENIDE logo, mark and icon set
recomplauncher.json   RecompLauncher / NEST manifest
```

Decrypted ELFs (`games/*/extracted/`), analysis outputs (`games/*/analysis/`),
lifted C++ (`games/*/recompiled/`), lifted SPU images (`games/*/spu/`), and
build trees (`build/`) are gitignored and never committed.

## Playing a release

Linux and Windows 10/11 (x86-64) with *Armored Core V* only, so far. You need a
processor with AVX2, Vulkan 1.1, and [RPCS3](https://rpcs3.net) with the PS3 firmware, your
dump of `BLUS30516` (as a folder) and its 01.03 update installed.

On Linux:

```sh
chmod +x Venide-PC-*.AppImage && ./Venide-PC-*.AppImage
```

On Windows, extract the whole `.zip` to a folder of yours and start `venide.exe`.

The Affogato Launcher opens, finds the game where RPCS3 has it, and has RPCS3
decrypt `EBOOT.BIN` the first time you play. More in
[port/release/README.txt](port/release/README.txt).

## Requirements to build

- Linux x86-64, Windows 10/11 x64, or macOS arm64
- Python 3.10+
- Clang or GCC (Linux/macOS) or Visual Studio 2022 / clang-cl (Windows), CMake 3.20+, Ninja
- SDL2 (Linux/macOS)
- The Vulkan headers and glslang (Linux/Windows; on Windows from the Vulkan SDK, or pass
  `-DPS3RECOMP_VULKAN_INCLUDE_DIR` and `-DCMAKE_PREFIX_PATH`)
- Your own legally dumped copy of *Armored Core V* (`BLUS30516`) and/or
  *Armored Core: Verdict Day* (`BLUS31194`), plus a way to decrypt `EBOOT.BIN`
  (e.g. RPCS3's `--decrypt`)

## Quickstart

Clone with the `ps3recomp` submodule:

```sh
git clone --recursive https://github.com/Zexyen/venide.git
cd venide
```

Run the pipeline for one or both titles:

```sh
# 1. Copy and decrypt EBOOT.BIN into games/<id>/extracted/ (read-only on source)
python3 scripts/build_venide.py decrypt --game acvd

# 2. Run ps3recomp analysis (OPD functions, imports, embedded SPU ELFs)
python3 scripts/build_venide.py analyze --game acvd

# 3. Lift PPU functions and SPU images
python3 scripts/build_venide.py lift --game acvd --spu

# 4. Configure and build (auto-detects lifted games, plus `venide` launcher)
#    (--vulkan: the renderer on Linux; Windows has it by default, leave it out on macOS)
python3 scripts/build_venide.py build --game acvd --vulkan

# 5. Launch via the unified launcher
./build/venide acvd
```

Pass `--game acv` or `--game both` to build *Armored Core V* or both titles.
With no games lifted yet, `cmake -B build -G Ninja && cmake --build build` still
configures and builds the `venide` launcher and `ps3recomp_runtime`.

## Affogato Launcher

To verify your PS3 dumps, run the build pipeline with live progress, edit
`pc_settings.ini`, and launch *Armored Core V* or *Verdict Day* from the
graphical launcher:

```sh
python3 launcher/affogato.py
```

The launcher uses Python's standard library only and listens on `127.0.0.1`
with a per-run token. Pass `--no-window` to print the local URL without opening
a Chromium app window, or `--release` when running beside prebuilt binaries.

For a unified launcher across all *Armored Core* static recompilation projects,
see [NEST](https://github.com/Zexyen/NEST).
