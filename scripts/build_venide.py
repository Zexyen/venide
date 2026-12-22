#!/usr/bin/env python3
"""
End-to-end Venide pipeline for Armored Core V (BLUS30516) and
Armored Core: Verdict Day (BLUS31194) on sp00nznet/ps3recomp.

Steps:
  decrypt  Copy EBOOT.BIN into games/<id>/extracted/ and decrypt via rpcs3 --decrypt
  analyze  Run ppu_loader.py, find_functions.py, and extract_spu_images.py
  lift     Lift PPU functions (ppu_lifter.py) and optionally SPU images
  build    Configure and compile via CMake + Ninja
  run      Launch via build/venide <id>
  all      decrypt -> analyze -> lift -> build
"""
from __future__ import annotations

import argparse
import hashlib
import json
import os
import shutil
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
ENGINE_TOOLS = ROOT / "engine" / "tools"
BUILD_DIR = ROOT / "build"


def sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def load_game(game_id: str, build_variant: str | None = None) -> tuple[dict, dict, Path]:
    gdir = ROOT / "games" / game_id
    meta = json.loads((gdir / "game.json").read_text(encoding="utf-8"))
    variant = build_variant or meta["target_build"]
    if variant not in meta["builds"]:
        sys.exit(f"[{game_id}] unknown build variant '{variant}' (choices: {', '.join(meta['builds'])})")
    return meta, meta["builds"][variant], gdir


def run_cmd(cmd: list[str], env: dict[str, str] | None = None) -> None:
    print("+", " ".join(cmd), flush=True)
    subprocess.run(cmd, check=True, env=env)


def step_decrypt(game_id: str, args: argparse.Namespace) -> None:
    meta, binfo, gdir = load_game(game_id, args.variant)
    src = Path(args.eboot).expanduser() if args.eboot else Path(binfo["source_eboot"]).expanduser()
    if not src.is_file():
        sys.exit(f"[{game_id}] source EBOOT.BIN not found: {src}\nPass --eboot /path/to/EBOOT.BIN")

    ext_dir = gdir / "extracted"
    ext_dir.mkdir(parents=True, exist_ok=True)
    dst_bin = ext_dir / "EBOOT.BIN"
    dst_elf = ext_dir / "EBOOT.elf"

    with src.open("rb") as f:
        magic = f.read(4)

    if magic == b"\x7fELF":
        # Already decrypted ELF: copy straight to EBOOT.elf without invoking rpcs3.
        if src.resolve() != dst_elf.resolve():
            shutil.copy2(src, dst_elf)
    else:
        # Never mutate the user's RPCS3 tree: copy first, then decrypt our copy.
        if src.resolve() != dst_bin.resolve():
            shutil.copy2(src, dst_bin)
        actual_self = sha256_file(dst_bin)
        expected_self = binfo.get("self_sha256")
        if expected_self and actual_self != expected_self:
            print(f"[{game_id}] WARNING: EBOOT.BIN SHA-256 differs from recorded reference:")
            print(f"  expected: {expected_self}")
            print(f"  actual:   {actual_self}")

        rpcs3 = shutil.which(args.rpcs3)
        if not rpcs3:
            sys.exit(f"[{game_id}] '{args.rpcs3}' not found on PATH; decrypt {dst_bin} -> {dst_elf} manually")

        env = os.environ.copy()
        env.setdefault("QT_QPA_PLATFORM", "offscreen")
        run_cmd([rpcs3, "--decrypt", str(dst_bin)], env=env)

        # rpcs3 writes EBOOT.elf beside EBOOT.BIN
        if not dst_elf.is_file():
            sys.exit(f"[{game_id}] expected decrypted ELF at {dst_elf}")

    actual_elf = sha256_file(dst_elf)
    expected_elf = binfo.get("elf_sha256")
    if expected_elf and actual_elf != expected_elf:
        print(f"[{game_id}] WARNING: EBOOT.elf SHA-256 differs from recorded reference:")
        print(f"  expected: {expected_elf}")
        print(f"  actual:   {actual_elf}")
    else:
        print(f"[{game_id}] decrypted OK: {dst_elf} ({actual_elf[:16]}...)")


def step_analyze(game_id: str, args: argparse.Namespace) -> None:
    _, binfo, gdir = load_game(game_id, args.variant)
    elf = gdir / "extracted" / "EBOOT.elf"
    if not elf.is_file():
        sys.exit(f"[{game_id}] {elf} not found; run 'decrypt' first")

    adir = gdir / "analysis"
    spu_dir = adir / "spu_elfs"
    adir.mkdir(parents=True, exist_ok=True)
    spu_dir.mkdir(parents=True, exist_ok=True)

    run_cmd([sys.executable, str(ENGINE_TOOLS / "ppu_loader.py"), str(elf), "-o", str(adir)])
    run_cmd([
        sys.executable, str(ENGINE_TOOLS / "find_functions.py"), str(elf),
        "--seed-json", str(adir / "EBOOT.functions.json"),
        "--output", str(adir / "functions.json"),
    ])
    if binfo.get("code_end"):
        code_end = int(str(binfo["code_end"]), 0)
        fjson = adir / "functions.json"
        funcs = json.loads(fjson.read_text(encoding="utf-8"))
        filtered = []
        for fn in funcs:
            s = int(fn["start"], 16) if isinstance(fn["start"], str) else int(fn["start"])
            e = int(fn["end"], 16) if isinstance(fn["end"], str) else int(fn["end"])
            if s >= code_end:
                continue
            if e > code_end:
                fn = dict(fn)
                fn["end"] = f"0x{code_end:x}" if isinstance(fn["end"], str) else code_end
            filtered.append(fn)
        dropped = len(funcs) - len(filtered)
        if dropped:
            fjson.write_text(json.dumps(filtered, indent=1), encoding="utf-8")
            print(f"[{game_id}] clipped {dropped} non-code entries >= 0x{code_end:x} ({len(filtered)} functions kept)")
    run_cmd([
        sys.executable, str(ENGINE_TOOLS / "extract_spu_images.py"), str(elf),
        "--output", str(spu_dir),
    ])


def detect_dev_flash(binfo: dict, cli_dev_flash: str | None = None) -> Path | None:
    candidates: list[Path] = []
    if cli_dev_flash:
        candidates.append(Path(cli_dev_flash).expanduser())
    if os.environ.get("PS3_DEV_FLASH"):
        candidates.append(Path(os.environ["PS3_DEV_FLASH"]).expanduser())
    if binfo.get("update_root"):
        upd = Path(binfo["update_root"]).expanduser()
        candidates.append(upd.parent.parent.parent / "dev_flash")
    candidates.append(Path.home() / ".config" / "rpcs3" / "dev_flash")
    for cand in candidates:
        if (cand / "sys" / "external" / "flashMP3.pic").is_file():
            return cand
    return None


def is_fmod_mixer_elf(elf_path: Path) -> bool:
    """Return True for a standalone FMOD SPU mixer ELF (p_vaddr >= 0x1000)."""
    import struct
    b = elf_path.read_bytes()
    if len(b) < 0x34 or b[:4] != b"\x7fELF":
        return False
    phoff = struct.unpack_from(">I", b, 0x1C)[0]
    phent, phnum = struct.unpack_from(">HH", b, 0x2A)
    exec_va = None
    for i in range(phnum):
        o = phoff + i * phent
        if o + 0x20 > len(b):
            break
        pt, _po, pv, _pp, _pfs, _pms, pf, _pa = struct.unpack_from(">IIIIIIII", b, o)
        if pt == 1 and (pf & 1):
            exec_va = pv
            break
    if exec_va is None or exec_va < 0x1000:
        return False
    return (b"Mp3SpuDecode" in b) or (b"PS3_SPURS_Master" in b)


def step_lift(game_id: str, args: argparse.Namespace) -> None:
    _, binfo, gdir = load_game(game_id, args.variant)
    elf = gdir / "extracted" / "EBOOT.elf"
    adir = gdir / "analysis"
    rdir = gdir / "recompiled"
    funcs_json = adir / "functions.json"
    if not funcs_json.is_file():
        funcs_json = adir / "EBOOT.functions.json"
    imports_json = adir / "EBOOT.imports.json"

    if not args.spu_only:
        if not elf.is_file() or not funcs_json.is_file() or not imports_json.is_file():
            sys.exit(f"[{game_id}] missing analysis artifacts; run 'analyze' first")

        rdir.mkdir(parents=True, exist_ok=True)
        cmd = [
            sys.executable, str(ENGINE_TOOLS / "ppu_lifter.py"), str(elf),
            "--functions", str(funcs_json),
            "--hle-stubs", str(imports_json),
            "--chunks", str(args.chunks),
            "--resv-open-count",
            "--weak",
            "--output", str(rdir),
        ]
        if binfo.get("code_end"):
            cmd += ["--code-end", str(binfo["code_end"])]
        if args.jobs:
            cmd += ["--jobs", str(args.jobs)]
        run_cmd(cmd)

    if args.spu or args.spu_only:
        spu_elfs = adir / "spu_elfs"
        spu_out = gdir / "spu"
        spu_out.mkdir(parents=True, exist_ok=True)
        spu_cmd = [
            sys.executable, str(ENGINE_TOOLS / "build_spu_workloads.py"),
            "--images", str(spu_elfs),
            "--lifted", str(spu_out),
            "--out", str(spu_out / "spu_workloads.c"),
            "--register-fn", f"venide_{game_id}_spu_register_all",
            "--constructor",
            "--title", f"venide_{game_id}",
            "--merge-chunks",
            "--const-rodata",
            "--pic-overlays",
            "--allow-partial",
        ]
        if args.relift_spu:
            spu_cmd.append("--relift")
        for elf_path in sorted(spu_elfs.glob("*.elf")):
            if is_fmod_mixer_elf(elf_path):
                spu_cmd += ["--return-entries", elf_path.stem]
        dev_flash = detect_dev_flash(binfo, args.dev_flash)
        if dev_flash is not None:
            mp3_pic = dev_flash / "sys" / "external" / "flashMP3.pic"
            print(f"[{game_id}] lifting external PIC overlay: {mp3_pic}")
            spu_cmd += ["--extra-pic", str(mp3_pic)]
        else:
            print(f"[{game_id}] note: dev_flash/sys/external/flashMP3.pic not found; MP3 SPU plugin will fall back to SPU_INTERP_UNLIFTED")
        run_cmd(spu_cmd)
        run_cmd([
            sys.executable, str(ROOT / "scripts" / "lift_spu_jobs.py"),
            "--game", game_id,
        ])


def step_build(games: list[str], args: argparse.Namespace) -> None:
    venide_games = "both" if len(games) == 2 else (games[0] if games else "auto")
    if args.auto_games:
        venide_games = "auto"

    cmake_cmd = [
        "cmake", "-S", str(ROOT), "-B", str(BUILD_DIR),
        f"-DVENIDE_GAMES={venide_games}",
    ]
    if shutil.which("ninja"):
        cmake_cmd += ["-G", "Ninja"]
    if os.name != "nt" and shutil.which("clang") and shutil.which("clang++") and not args.gcc:
        cmake_cmd += ["-DCMAKE_C_COMPILER=clang", "-DCMAKE_CXX_COMPILER=clang++"]
        if shutil.which("ld.lld"):
            cmake_cmd += [
                "-DCMAKE_EXE_LINKER_FLAGS=-fuse-ld=lld",
                "-DCMAKE_SHARED_LINKER_FLAGS=-fuse-ld=lld",
            ]
    if args.vulkan:
        cmake_cmd += ["-DPS3RECOMP_RSX_VULKAN=ON"]
    if args.build_type:
        cmake_cmd += [f"-DCMAKE_BUILD_TYPE={args.build_type}"]

    run_cmd(cmake_cmd)
    build_cmd = ["cmake", "--build", str(BUILD_DIR)]
    if args.jobs:
        build_cmd += ["-j", str(args.jobs)]
    run_cmd(build_cmd)


def step_run(game_id: str, args: argparse.Namespace) -> None:
    _, binfo, gdir = load_game(game_id, args.variant)
    launcher = BUILD_DIR / ("venide.exe" if os.name == "nt" else "venide")
    if not launcher.is_file():
        sys.exit(f"launcher not built at {launcher}; run 'build' first")

    elf = gdir / "extracted" / "EBOOT.elf"
    env = os.environ.copy()
    if "PS3_VFS_ROOT" not in env and binfo.get("vfs_root"):
        vfs = Path(binfo["vfs_root"]).expanduser()
        if vfs.is_dir():
            env["PS3_VFS_ROOT"] = str(vfs)
    if "PS3_HDD0_ROOT" not in env and binfo.get("update_root"):
        upd = Path(binfo["update_root"]).expanduser()
        # update_root is .../dev_hdd0/game/<TITLE_ID>; PS3_HDD0_ROOT wants .../dev_hdd0
        hdd0 = upd.parent.parent
        if hdd0.is_dir():
            env["PS3_HDD0_ROOT"] = str(hdd0)
    if "PS3_GAMEDATA_ROOT" not in env:
        save_root = ROOT / "games" / "save"
        save_root.mkdir(parents=True, exist_ok=True)
        env["PS3_GAMEDATA_ROOT"] = str(save_root)
    if "PS3_DEV_FLASH" not in env:
        flash = detect_dev_flash(binfo, getattr(args, "dev_flash", None))
        if flash is not None:
            env["PS3_DEV_FLASH"] = str(flash)
    env.setdefault("PS3RECOMP_GCM_SPU_PUT_KICK", "1")
    env.setdefault("PS3RECOMP_GCM_PPU_PUT_KICK", "1")
    env.setdefault("GCM_FIFO_SEGMENT", "0x8000")
    env.setdefault("PS3RECOMP_VK_GUEST_PROGRAMS", "1")
    env.setdefault("PS3RECOMP_VK_WINDOW", "1")
    env.setdefault("VK_DRAW_BATCH", "1")
    env.setdefault("PS3RECOMP_VK_DIRECT_PRESENT", "1")
    env.setdefault("PS3RECOMP_RSX_PRESENT_THREAD", "1")
    env.setdefault("PS3RECOMP_RSX_PRESENT_THREAD_DEPTH", "2")
    env.setdefault("SPU_INTERP_UNLIFTED", "1")
    env.setdefault("SPU_FLOAT_RZ", "1")
    env.setdefault("SPU_MFC_LOOKUP_CACHE", "1")
    env.setdefault("PS3RECOMP_SPU_LIVE_HOLDERS", "1")
    env.setdefault("PS3RECOMP_PPU_RESV_OPEN_COUNT", "1")
    env.setdefault("PS3RECOMP_USLEEP_SPIN_US", "64")
    env.setdefault("PS3RECOMP_GCM_FLIP_PACING", "adaptive")
    env.setdefault("PS3_VERBOSE", "0")
    env.setdefault("GCM_HANDLER_THREAD", "1")

    if args.res_scale:
        env["PS3RECOMP_RSX_RES_SCALE"] = str(args.res_scale)
    run_cmd([str(launcher), game_id, str(elf)], env=env)


def main() -> None:
    ap = argparse.ArgumentParser(description="Venide build & recompilation pipeline")
    ap.add_argument("action", choices=["decrypt", "analyze", "lift", "build", "run", "all"])
    ap.add_argument("--game", choices=["acv", "acvd", "both"], default="acvd",
                    help="Target game(s) (default: acvd)")
    ap.add_argument("--variant", default=None,
                    help="Build variant key in game.json (e.g. disc_100, update_103, update_102)")
    ap.add_argument("--eboot", default=None, help="Explicit path to source EBOOT.BIN")
    ap.add_argument("--rpcs3", default="rpcs3", help="rpcs3 binary for --decrypt")
    ap.add_argument("--chunks", type=int, default=64,
                    help="Number of lifted C++ chunks for ppu_lifter.py (default: 64)")
    ap.add_argument("--spu", action="store_true", help="Also lift embedded SPU ELFs during lift")
    ap.add_argument("--spu-only", action="store_true", help="Only lift SPU ELFs/PIC overlays/jobs (skip PPU lift)")
    ap.add_argument("--relift-spu", action="store_true", help="Pass --relift to build_spu_workloads.py")
    ap.add_argument("--dev-flash", default=None, help="Explicit path to PS3 dev_flash directory (for flashMP3.pic)")
    ap.add_argument("--vulkan", action="store_true", help="Enable PS3RECOMP_RSX_VULKAN on Linux (Windows always has it)")
    ap.add_argument("--gcc", action="store_true", help="Use default compiler instead of preferring Clang + lld")
    ap.add_argument("--build-type", default=None, help="CMAKE_BUILD_TYPE (default: toolkit -O1)")
    ap.add_argument("--auto-games", action="store_true",
                    help="Pass -DVENIDE_GAMES=auto during build")
    ap.add_argument("--res-scale", default=None,
                    help="Internal RSX render resolution for 'run' (e.g. 720p, 1080p, 1440p, 2160p, 4K)")
    ap.add_argument("-j", "--jobs", type=int, default=None, help="Parallel jobs")
    args = ap.parse_args()

    games = ["acv", "acvd"] if args.game == "both" else [args.game]

    if args.action == "decrypt":
        for g in games:
            step_decrypt(g, args)
    elif args.action == "analyze":
        for g in games:
            step_analyze(g, args)
    elif args.action == "lift":
        for g in games:
            step_lift(g, args)
    elif args.action == "build":
        step_build(games, args)
    elif args.action == "run":
        if len(games) != 1:
            sys.exit("'run' requires a single --game (acv or acvd)")
        step_run(games[0], args)
    elif args.action == "all":
        for g in games:
            step_decrypt(g, args)
            step_analyze(g, args)
            step_lift(g, args)
        step_build(games, args)


if __name__ == "__main__":
    main()
