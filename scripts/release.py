#!/usr/bin/env python3
"""Builds the Linux release: build/release/Venide-PC-<version>-linux-x64.AppImage.

    python3 scripts/release.py                  # build in the container, then package
    python3 scripts/release.py --package-only   # package build/linux again

Needs Docker and the lifted sources of the game (build_venide.py lift --spu).
Everything is compiled in packaging/linux/Dockerfile's Ubuntu 22.04. The game is built twice,
for AVX2 and for AVX-512; `venide` starts the one the processor can run. The
package holds the translated program, the launcher and licences: no game data,
no code lifted from the PS3 firmware. Publishing is done by hand.
"""
from __future__ import annotations

import argparse
import hashlib
import json
import os
import re
import shutil
import subprocess
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
OUT = ROOT / "build" / "linux"
RELEASE = ROOT / "build" / "release"
IMAGE = "venide-linux"
GAME = "acv"  # shortcut: one game, add acvd once its release build has been played
PROGRAMS = ("venide", f"venide-{GAME}", f"venide-{GAME}-avx512")
SDL3 = "libSDL3.so.0"  # the game loads it from its own folder (packaging/linux/Dockerfile)
SYSTEM_LIBS = {"libc.so.6", "libm.so.6", "libdl.so.2", "libpthread.so.0", "librt.so.1", "ld-linux-x86-64.so.2"}

BUILD = f"""set -e
export CCACHE_DIR=/build/ccache
for avx512 in OFF ON; do
    dir=/build/cmake; [ $avx512 = ON ] && dir=/build/cmake-avx512
    cmake -S /src -B $dir -G Ninja \\
        -DCMAKE_C_COMPILER=clang-23 -DCMAKE_CXX_COMPILER=clang++-23 \\
        -DCMAKE_C_COMPILER_LAUNCHER=ccache -DCMAKE_CXX_COMPILER_LAUNCHER=ccache \\
        -DCMAKE_C_FLAGS="-ffile-prefix-map=/src/= -ffile-prefix-map=/build/=" \\
        -DCMAKE_CXX_FLAGS="-ffile-prefix-map=/src/= -ffile-prefix-map=/build/=" \\
        -DCMAKE_EXE_LINKER_FLAGS="-fuse-ld=lld -static-libstdc++ -static-libgcc" \\
        -DCMAKE_BUILD_WITH_INSTALL_RPATH=ON -DCMAKE_INSTALL_RPATH='$ORIGIN' \\
        -DCMAKE_PREFIX_PATH=/opt/deps -DVENIDE_GAMES={GAME} -DPS3RECOMP_RSX_VULKAN=ON \\
        -DPS3RECOMP_ATRAC_LGPL=OFF -DVENIDE_SPU_AVX512=$avx512 -DVENIDE_SPU_FIRMWARE=OFF
    grep -q "PS3RECOMP_HAVE_SPIRV_TRANSLATION=1" $dir/build.ninja || {{ echo "glslang was not found"; exit 1; }}
    # (VenideGame.cmake runs a test program before it uses AVX-512)
    if [ $avx512 = ON ] && ! grep -q -- "-mavx512vbmi" $dir/build.ninja; then
        echo "the AVX-512 program can only be built on a processor with AVX-512 VBMI"; exit 1
    fi
    cmake --build $dir --target venide venide-{GAME}
done
strip -o /out/venide /build/cmake/venide
strip -o /out/venide-{GAME} /build/cmake/venide-{GAME}
strip -o /out/venide-{GAME}-avx512 /build/cmake-avx512/venide-{GAME}
cp -L /opt/deps/lib/{SDL3} /out/
cd /build && rm -rf affogato
pyinstaller --noconfirm --log-level WARN --onedir --name affogato --distpath /build --workpath /build/pyinstaller \\
    --specpath /build --add-data /src/launcher/ui:ui --add-data /src/launcher/settings.json:. \\
    --exclude-module tkinter --exclude-module _ssl --exclude-module _hashlib --exclude-module lzma \\
    --exclude-module bz2 --exclude-module readline /src/launcher/affogato.py
rm -rf /out/affogato /out/licences && cp -r affogato /out/ && cp -r /opt/licences /out/
"""


def fail(why: str) -> None:
    raise SystemExit(f"release: {why}")


def run(cmd: list, **kw) -> subprocess.CompletedProcess:
    result = subprocess.run([str(c) for c in cmd], **kw)
    if result.returncode:
        fail(f"{cmd[0]} failed ({result.returncode}) {(result.stderr or '') if kw.get('text') else ''}")
    return result


def container(script: str, *mounts: str) -> None:
    script += f"\nchown -R {os.getuid()}:{os.getgid()} /out\n"
    mounts = [m for mount in mounts for m in ("-v", mount)]
    run(["docker", "run", "--rm", "-e", "PYTHONDONTWRITEBYTECODE=1", "-v", f"{ROOT}:/src:ro", *mounts,
         IMAGE, "bash", "-c", script])


def check_program(exe: Path, game_elf: bytes) -> None:
    """Refuse a program that needs a library installed, names a folder of a build machine, or holds
    a piece of the game's own executable."""
    dynamic = run(["readelf", "-d", exe], capture_output=True, text=True).stdout
    needed = set(re.findall(r"\(NEEDED\).*\[(.+)\]", dynamic))
    if needed - SYSTEM_LIBS:
        fail(f"{exe.name} needs {', '.join(sorted(needed - SYSTEM_LIBS))} installed")
    data = exe.read_bytes()
    # (/home/00000001/ is the PS3's own, for saves)
    found = re.search(rb"/(?:home/(?!\d{8}/)[\w.-]+/|src/(?:engine|games|port)/|build/cmake)[^\0]*", data)
    if found:
        fail(f"{exe.name} names a build folder: {found.group()[:120].decode(errors='replace')}")
    for at in range(0, len(game_elf) - 64, 16384):
        piece = game_elf[at:at + 64]
        if len(set(piece)) > 24 and piece in data:
            fail(f"{exe.name} holds bytes of EBOOT.elf (offset {at:#x})")


def notices() -> str:
    parts = [("Venide", ROOT / "LICENSE"), ("ps3recomp", ROOT / "engine" / "LICENSE"),
             ("Orbitron (font)", ROOT / "launcher/ui/fonts/OFL-Orbitron.txt"),
             ("Rajdhani (font)", ROOT / "launcher/ui/fonts/OFL-Rajdhani.txt"),
             *((p.stem, p) for p in sorted((OUT / "licences").iterdir()))]
    return "\n\n".join(f"{name}\n{'=' * len(name)}\n\n{path.read_text(encoding='utf-8', errors='replace').strip()}"
                       for name, path in parts) + "\n"


def stage(appdir: Path, version: str) -> None:
    shutil.rmtree(appdir, ignore_errors=True)
    bin_dir, doc = appdir / "usr/bin", appdir / "usr/share/doc/venide"
    doc.mkdir(parents=True)
    shutil.copytree(OUT / "affogato", bin_dir / "affogato", symlinks=True)
    for exe in (*PROGRAMS, SDL3):
        shutil.copy2(OUT / exe, bin_dir / exe)
    for path in ("assets/icon.png", "assets/venide-patch.png", "games/acv/game.json", "games/acvd/game.json"):
        (bin_dir / "affogato" / path).parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(ROOT / path, bin_dir / "affogato" / path)
    readme = (ROOT / "port/release/README.txt").read_text(encoding="utf-8")
    (doc / "README.txt").write_text(readme.replace("{version}", version), encoding="utf-8")
    (doc / "THIRD-PARTY-NOTICES.txt").write_text(notices(), encoding="utf-8")
    shutil.copyfile(ROOT / "recomplauncher.json", appdir / "recomplauncher.json")
    shutil.copyfile(ROOT / "assets/icon.png", appdir / "venide.png")
    (appdir / ".DirIcon").symlink_to("venide.png")
    (appdir / "venide.desktop").write_text(
        "[Desktop Entry]\nType=Application\nName=Venide\nComment=Armored Core V native PC port\n"
        "Exec=venide\nIcon=venide\nCategories=Game;\nTerminal=false\n", encoding="utf-8")
    (appdir / "AppRun").write_text(
        '#!/bin/sh\nHERE="$(dirname "$(readlink -f "$0")")"\nexec "$HERE/usr/bin/venide" "$@"\n', encoding="utf-8")
    (appdir / "AppRun").chmod(0o755)


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--package-only", action="store_true", help="package build/linux again, build nothing")
    args = parser.parse_args()

    meta = json.loads((ROOT / "games" / GAME / "game.json").read_text(encoding="utf-8"))
    elf = ROOT / "games" / GAME / "extracted" / "EBOOT.elf"
    game_elf = elf.read_bytes() if elf.is_file() else fail(f"no {elf}: decrypt, analyze and lift the game first")
    if hashlib.sha256(game_elf).hexdigest() != meta["builds"][meta["target_build"]]["elf_sha256"]:
        fail(f"{elf} is not {meta['target_build']}, the version the launcher accepts")

    if not args.package_only:
        for lifted in ("recompiled/ppu_recomp.h", "spu/spu_workloads.c"):
            if not (ROOT / "games" / GAME / lifted).is_file():
                fail(f"no games/{GAME}/{lifted}: run build_venide.py lift --game {GAME} --spu")
        OUT.mkdir(parents=True, exist_ok=True)
        run(["docker", "build", "-t", IMAGE, ROOT / "packaging" / "linux"])
        container(BUILD, "venide_linux:/build", f"{OUT}:/out")

    for exe in (*PROGRAMS, SDL3):
        check_program(OUT / exe, game_elf)
    RELEASE.mkdir(parents=True, exist_ok=True)
    name = f"{meta['release']['name']}-{meta['version']}-linux-x64.AppImage"
    stage(RELEASE / "AppDir", meta["version"])
    container(f"ARCH=x86_64 APPIMAGE_EXTRACT_AND_RUN=1 appimagetool --no-appstream /out/AppDir /out/{name}",
              f"{RELEASE}:/out")
    package = RELEASE / name
    digest = hashlib.sha256(package.read_bytes()).hexdigest()
    (RELEASE / "SHA256SUMS.txt").write_text(f"{digest}  {name}\n", encoding="utf-8")
    print(f"release: {package} ({package.stat().st_size / 1e6:.1f} MB)")


if __name__ == "__main__":
    main()
