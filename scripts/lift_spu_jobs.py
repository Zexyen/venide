#!/usr/bin/env python3
"""
Extract and lift Sony SDK `JOBCRT Ver13` raw SPURS job binaries embedded in a
Venide PPU EBOOT.elf (Armored Core V / Verdict Day), and emit
`games/<id>/spu/jobmods_register.c` registering every job by FNV-1a-64
fingerprint with ps3recomp's `spu_workload_dispatch_job()`.

Each `JOBCRT Ver13` binary is 128-byte aligned inside EBOOT.elf with:
  +0x00..+0x1F : entry stub (loaded at LS 0x0, entry 0x0)
  +0x30..+0x3B : ASCII "JOBCRT Ver13"
  +0x3C..+0x3F : u32 BE payload size (total binary size = payload_size + 0x50)

Jobs linked without the CRT (Dantelion2's event-flag and copy jobs) carry the
same entry stub but no `JOBCRT` tag and no size, see `find_raw_binaries()`.
"""
from __future__ import annotations

import argparse
import os
import re
import struct
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
ENGINE_TOOLS = ROOT / "engine" / "tools"
sys.path.insert(0, str(ENGINE_TOOLS))

from build_spu_workloads import debase_includes, fnv1a64  # type: ignore
from wrap_spu_elf import wrap  # type: ignore


def parse_elf64_loads(data: bytes) -> list[tuple[int, int, int]]:
    e_phoff = struct.unpack_from(">Q", data, 0x20)[0]
    e_phentsize, e_phnum = struct.unpack_from(">HH", data, 0x36)
    loads = []
    for i in range(e_phnum):
        off = e_phoff + i * e_phentsize
        p_type, _flags, p_offset, p_vaddr, _paddr, p_filesz, _memsz, _align = (
            struct.unpack_from(">IIQQQQQQ", data, off)
        )
        if p_type == 1 and p_filesz:
            loads.append((p_offset, p_offset + p_filesz, p_vaddr))
    return loads


def off_to_va(loads: list[tuple[int, int, int]], off: int) -> int:
    for s, e, va in loads:
        if s <= off < e:
            return va + (off - s)
    return 0


def find_jobcrt_binaries(data: bytes) -> list[tuple[int, bytes, bytes, int]]:
    loads = parse_elf64_loads(data)
    jobs: list[tuple[int, bytes, bytes, int]] = []
    for m in re.finditer(rb"JOBCRT Ver1[0-9]", data):
        idx = m.start()
        if idx < 0x30:
            continue
        base_off = idx - 0x30
        va = off_to_va(loads, base_off)
        if not va or (va & 0x7F) != 0:
            continue
        payload_sz, code_end = struct.unpack_from(">II", data, base_off + 0x3C)
        total_sz = payload_sz + 0x50
        if total_sz < 0x80 or base_off + total_sz > len(data):
            continue
        blob50 = data[base_off:base_off + total_sz]
        blob60 = data[base_off:base_off + total_sz + 0x10] if base_off + total_sz + 0x10 <= len(data) else b""
        jobs.append((va, blob50, blob60, code_end))
    return jobs


# The job entry stub after its four per-binary `ila` words.
STUB = bytes.fromhex("4401285032000080") * 2


def find_raw_binaries(data: bytes) -> list[tuple[int, bytes]]:
    """Jobs without a JOBCRT header, as (va, image up to the next image)."""
    loads = parse_elf64_loads(data)
    # Only the first branch target differs between stubs: match up to the second `br`.
    stubs = [m.start() - 0x10 for m in re.finditer(re.escape(STUB[:14]), data)]
    stubs = [o for o in stubs if off_to_va(loads, o) and off_to_va(loads, o) % 0x80 == 0]
    images = sorted(stubs + [m.start() for m in re.finditer(rb"\x7fELF", data)])
    jobs = []
    for off in stubs:
        end = next((i for i in images if i > off), 0)
        if data[off + 0x30:off + 0x3A] == b"JOBCRT Ver" or not end:
            continue
        jobs.append((off_to_va(loads, off), data[off:end]))
    return jobs


def raw_sizes(blob: bytes) -> range:
    """Every size the descriptor may give: the real one is only in PPU code, and
    the bytes past the last non-zero one are zeros, so each size names this job."""
    return range((len(blob.rstrip(b"\0")) + 15) & ~15, len(blob) + 1, 16)


def lift_all(eboot_elf: Path, spu_dir: Path, game_id: str, id_base: int, reg_only: bool = False) -> None:
    data = eboot_elf.read_bytes()
    jobs = find_jobcrt_binaries(data)
    # (va, image to lift, {name suffix: image as the dispatcher may hash it})
    images = []
    for va, blob, blob60, _code_end in jobs:
        images.append((va, blob, {
            "": blob,
            ".s40": blob[:-0x10] if len(blob) > 0x50 else blob,
            ".s60": blob60 or blob,
        }))
    raws = find_raw_binaries(data)
    for va, blob in raws:
        images.append((va, blob, {f".raw{n:X}": blob[:n] for n in raw_sizes(blob)}))
    print(f"[{game_id}] Found {len(jobs)} JOBCRT Ver1x and {len(raws)} raw SPU job binary/binaries in {eboot_elf}")
    spu_dir.mkdir(parents=True, exist_ok=True)

    lifter = ENGINE_TOOLS / "spu_lifter.py"
    entries: list[tuple[str, str, dict[int, str], int]] = []  # (name, prefix, {fingerprint: suffix}, image_id)

    for i, (va, blob, variants) in enumerate(images):
        name = f"spujob_{i:02d}_at_{va:08X}"
        prefix = f"{name}_"
        out_dir = spu_dir / name
        out_dir.mkdir(parents=True, exist_ok=True)
        recomp_c = out_dir / "spu_recomp.c"
        recomp_h = out_dir / "spu_recomp.h"

        if not (reg_only and recomp_c.is_file() and recomp_h.is_file()):
            bin_path = out_dir / "job.bin"
            elf_path = out_dir / "job.elf"
            bin_path.write_bytes(blob)
            elf_path.write_bytes(wrap(blob, base=0, entry=0))

            cmd = [
                sys.executable, str(lifter),
                str(bin_path),
                "--base", "0",
                "--auto-functions", str(elf_path),
                "--extra-funcs", "0x0",
                "--merge-chunks",
                "--const-rodata",
                "--symbol-prefix", prefix,
                "--output", str(out_dir),
            ]
            res = subprocess.run(cmd, capture_output=True, text=True)
            if res.returncode != 0:
                print(f"  FAIL {name}: {res.stdout}\n{res.stderr}", file=sys.stderr)
                continue

            if not recomp_c.is_file() or not recomp_h.is_file():
                print(f"  FAIL {name}: missing spu_recomp.{{c,h}}", file=sys.stderr)
                continue
            debase_includes(str(recomp_c))
            debase_includes(str(recomp_h))

        hdr_txt = recomp_h.read_text()
        if f"{prefix}spu_func_00000000(" not in hdr_txt:
            print(f"  WARN {name}: missing entry {prefix}spu_func_00000000", file=sys.stderr)
            continue

        fps: dict[int, str] = {}
        for suffix, image in variants.items():
            fps.setdefault(fnv1a64(image), suffix)
        image_id = id_base + i
        entries.append((name, prefix, fps, image_id))
        print(f"  OK [{i:2d}] {name} size={len(blob):5d} id={image_id} fp=" + " ".join(f"0x{fp:016X}" for fp in fps))

    reg_path = spu_dir / "jobmods_register.c"
    lines = [
        "/* jobmods_register.c -- GENERATED by scripts/lift_spu_jobs.py.",
        f" * Registers {len(entries)} lifted SPURS job binaries for venide_{game_id}. */",
        '#include "spu_workload.h"',
        "",
        "extern void spu_begin_image(int image_id);",
        "",
    ]
    for _name, prefix, _fps, _img_id in entries:
        lines.append(f"extern void {prefix}spu_func_00000000(spu_context*);")
        lines.append(f"extern void {prefix}spu_recomp_register(void);")
    lines.append("")
    fn_name = f"venide_{game_id}_spu_jobs_register_all"
    lines.append(f"void {fn_name}(void)")
    lines.append("{")
    for name, prefix, fps, img_id in entries:
        lines.append(f"    spu_begin_image({img_id}); {prefix}spu_recomp_register();")
        for fp, suffix in fps.items():
            lines.append(
                f'    spu_workload_register_img(0x{fp:016X}ULL, {prefix}spu_func_00000000, {img_id}, "{name}{suffix}");'
            )
    lines.append("}")
    lines.append("")
    lines.append("#if defined(__GNUC__) || defined(__clang__)")
    lines.append(f"__attribute__((constructor)) static void {fn_name}_ctor(void) {{ {fn_name}(); }}")
    lines.append("#elif defined(_MSC_VER)")
    lines.append('#pragma section(".CRT$XCU", read)')
    lines.append(f"static void __cdecl {fn_name}_ctor(void) {{ {fn_name}(); }}")
    lines.append(f'__declspec(allocate(".CRT$XCU")) void (__cdecl * {fn_name}_ctor_ptr)(void) = {fn_name}_ctor;')
    lines.append("#endif")
    lines.append("")

    reg_path.write_text("\n".join(lines))
    print(f"[{game_id}] Wrote {reg_path} with {len(entries)}/{len(images)} lifted job(s)")


def main() -> None:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--game", choices=["acv", "acvd"], default="acv")
    ap.add_argument("--id-base", type=int, default=100)
    ap.add_argument("--reg-only", action="store_true", help="Only regenerate jobmods_register.c")
    args = ap.parse_args()
    gdir = ROOT / "games" / args.game
    lift_all(gdir / "extracted" / "EBOOT.elf", gdir / "spu", args.game, args.id_base, args.reg_only)


if __name__ == "__main__":
    main()
