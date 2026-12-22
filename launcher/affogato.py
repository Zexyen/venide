#!/usr/bin/env python3
"""Affogato Launcher for Venide: checks PS3 dumps, builds the port, edits settings and starts a game.

    python3 launcher/affogato.py [--exe build/venide] [--data DIR] [--port 0] [--no-window]

Venide is a shared native PC recompilation of Armored Core V (BLUS30516) and
Armored Core: Verdict Day (BLUS31194) on sp00nznet/ps3recomp. The launcher verifies
your own PS3 game dumps (PARAM.SFO + SELF/ELF SHA-256), drives scripts/build_venide.py
for whichever games have verified dumps, edits pc_settings.ini, and starts the chosen
title via `venide --title <game> ...`.

A small HTTP server on 127.0.0.1 serves launcher/ui/index.html and a JSON API.
Every /api/ request needs the per-run token the page is served with, and every
request a localhost Host header. Python standard library only.
"""

from __future__ import annotations

import argparse
import collections
import glob
import hashlib
import hmac
import http.server
import json
import os
import re
import secrets
import shutil
import signal
import struct
import subprocess
import sys
import tempfile
import threading
import time
import traceback
import webbrowser

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.dirname(HERE)

PLATFORM = (
    "windows" if sys.platform == "win32"
    else "macos" if sys.platform == "darwin"
    else "linux" if sys.platform.startswith("linux")
    else "other"
)
EXE_EXT = ".exe" if PLATFORM == "windows" else ""
EXE_NAME = "venide" + EXE_EXT
HEADER = "# Venide PC port settings (Affogato Launcher / RecompLauncher).\n"
MAX_BODY = 64 * 1024
LOG_LINES = 2000

# Built-in fallback definitions (used in release mode when games/<id>/game.json isn't present).
# Source checkouts override/extend builds from games/<id>/game.json.
GAMES = [
    {
        "id": "acv",
        "title": "Armored Core V",
        "short": "ARMORED CORE V",
        "serial": "BLUS-30516",
        "title_id": "BLUS30516",
        "binary_stem": "venide-acv",
        "setting": "game_acv",
        "update_setting": "update_acv",
        "target_build": "update_103",
        "builds": {
            "disc_100": {
                "app_ver": "01.00",
                "self_sha256": "7860b4937847e067594673eeccdf9ef91d245060e69bf906f8b878c617f8520b",
                "elf_sha256": "16e853dd189f44ba36f6a13a9ce2ad6ad11314305570950e98e7e52d2879bb7d",
            },
            "update_103": {
                "app_ver": "01.03",
                "self_sha256": "ed6aa18af59d601483adb19c372b969102724cc6c54e8b25832fc3094c5e7cd4",
                "elf_sha256": "6adc2112efb2fde0bdf630802388cd24bd0c3465e994bfb54d37481b9fa3d801",
            },
        },
    },
    {
        "id": "acvd",
        "title": "Armored Core: Verdict Day",
        "short": "VERDICT DAY",
        "serial": "BLUS-31194",
        "title_id": "BLUS31194",
        "binary_stem": "venide-acvd",
        "setting": "game_acvd",
        "update_setting": "update_acvd",
        "target_build": "update_102",
        "builds": {
            "disc_100": {
                "app_ver": "01.00",
                "self_sha256": "d832c502b4938e2396b676319b35c997721a8a73c27c354f03974fd5b5e7a884",
                "elf_sha256": "58242fdddb81afdc4ef5ad29cd29efbb4b2886a4dabeba4c456ce02ad3c57b3d",
            },
            "update_102": {
                "app_ver": "01.02",
                "self_sha256": "9727c54305741a21b9cd661a26e0bf0d024e9e9c94c46a7f8d3ace44843123ce",
                "elf_sha256": "3fe28771dd4b72a35bc88e86057fdff69223039f791796cd7acfb8817581e24a",
            },
        },
    },
]
GAME_IDS = [g["id"] for g in GAMES]

# (id, name, weight): each step's share of a full build's time (scripts/build_venide.py).
STEPS = [
    ("verify", "Verify game dumps", 1),
    ("decrypt", "Decrypt EBOOT.BIN to ELF", 4),
    ("analyze", "Analyze PPU & SPU images", 12),
    ("lift", "Lift PPU & SPU to C++", 43),
    ("compile", "Compile and link Venide", 40),
]
FONTS = [
    "orbitron-700.woff2",
    "orbitron-900.woff2",
    "rajdhani-500.woff2",
    "rajdhani-600.woff2",
    "rajdhani-700.woff2",
]
REGIONS = {
    "BLUS": "NTSC-U",
    "BCUS": "NTSC-U",
    "NPUB": "NTSC-U",
    "BLES": "PAL",
    "BCES": "PAL",
    "NPEB": "PAL",
    "BLJM": "NTSC-J",
    "BLJS": "NTSC-J",
    "BCJS": "NTSC-J",
    "NPJB": "NTSC-J",
    "BLAS": "Asia",
    "BCAS": "Asia",
}


def game_by_id(gid):
    return next((g for g in GAMES if g["id"] == gid), None)


def exit_message(game: dict, code: int):
    """What a game's exit code means for the player (port/launcher/venide_main.cpp), or None."""
    if code == 65:
        return (
            "The %s game dump isn't a valid %s copy. Pick your dump again in ASSEMBLY."
            % (game["title"], game["title_id"])
        )
    if code == 66:
        return (
            "The %s game dump or decrypted EBOOT.elf could not be found. Pick your copy again in ASSEMBLY."
            % game["title"]
        )
    if code == 67:
        return "This processor has no AVX2, which %s needs." % game["title"]
    return None


class ApiError(Exception):
    def __init__(self, status: int, message: str):
        super().__init__(message)
        self.status = status
        self.message = message


# ------------------------------------------------------------------ the settings file (pc_settings.ini)

def _trim(text: str) -> str:
    return text.strip(" \t\r\n")


def parse_ini(data: bytes) -> dict:
    """Read pc_settings.ini keys and values."""
    values = {}
    for n, line in enumerate(data.decode("utf-8", "surrogateescape").split("\n")):
        if n == 0 and line.startswith("\ufeff"):
            line = line[1:]
        if not line or line[0] == "#" or "=" not in line:
            continue
        key, _, value = line.partition("=")
        if _trim(key):
            values[_trim(key)] = _trim(value)
    return values


def format_ini(values: dict, platform: str = PLATFORM) -> bytes:
    """Format pc_settings.ini sorted by key, with CRLF on Windows and LF elsewhere."""
    newline = b"\r\n" if platform == "windows" else b"\n"
    lines = [HEADER.rstrip("\n").encode("utf-8")]
    for key in sorted(values, key=lambda k: k.encode("utf-8", "surrogateescape")):
        lines.append(
            key.encode("utf-8", "surrogateescape")
            + b"="
            + values[key].encode("utf-8", "surrogateescape")
        )
    return newline.join(lines) + newline


def read_settings(path: str) -> dict:
    try:
        with open(path, "rb") as handle:
            return parse_ini(handle.read())
    except FileNotFoundError:
        return {}


def write_settings(path: str, values: dict) -> None:
    folder = os.path.dirname(path)
    os.makedirs(folder, exist_ok=True)
    fd, temp = tempfile.mkstemp(prefix=".pc_settings.", dir=folder)
    try:
        with os.fdopen(fd, "wb") as handle:
            handle.write(format_ini(values))
        os.replace(temp, path)
    except BaseException:
        try:
            os.unlink(temp)
        except OSError:
            pass
        raise


def catalog_rows(catalog: dict, platform: str = PLATFORM) -> dict:
    """Each key's row for this platform."""
    return {
        row["key"]: row
        for tab in catalog["tabs"]
        for row in tab["rows"]
        if platform in row.get("platforms", [platform])
    }


def validate(catalog: dict, key, value, platform: str = PLATFORM) -> None:
    """Raises ApiError(400) unless `value` (a string, or None to remove the key) suits `key`'s row."""
    row = catalog_rows(catalog, platform=platform).get(key) if isinstance(key, str) else None
    if row is None:
        raise ApiError(400, "There's no setting called %r." % (key,))
    if value is None:
        return
    if not isinstance(value, str) or any(c in value for c in "\r\n\0"):
        raise ApiError(400, "A setting's value must be one line of text.")
    kind = row["kind"]
    if kind == "choice" and value not in row["values"]:
        raise ApiError(400, "%s can't be %r." % (row["label"], value))
    if kind == "slider":
        if (
            not re.fullmatch(r"-?[0-9]+", value)
            or not row["min"] <= int(value) <= row["max"]
            or (int(value) - row["min"]) % row["step"]
        ):
            raise ApiError(
                400,
                "%s must be a whole number from %d to %d in steps of %d."
                % (row["label"], row["min"], row["max"], row["step"]),
            )
    if kind == "key" and value != "NONE" and value not in catalog.get("key_names", {}).values():
        raise ApiError(400, "%r isn't a key the game can use." % value)


# ------------------------------------------------------------------ PS3 PARAM.SFO & SELF/ELF verification

def parse_param_sfo(path: str) -> dict:
    """Parse a PlayStation 3 PARAM.SFO file (stdlib only). Raises ValueError on invalid files."""
    with open(path, "rb") as handle:
        data = handle.read()
    if len(data) < 20 or data[:4] != b"\x00PSF":
        raise ValueError("Not a valid PS3 PARAM.SFO file (bad magic).")
    _magic, _version, key_table_off, data_table_off, entry_count = struct.unpack_from("<4sIIII", data, 0)
    if entry_count > 1024 or 20 + entry_count * 16 > len(data):
        raise ValueError("Truncated PARAM.SFO index table.")
    entries = {}
    for i in range(entry_count):
        key_off, data_fmt, data_len, _data_max, data_off = struct.unpack_from("<HHIII", data, 20 + i * 16)
        k_start = key_table_off + key_off
        k_end = data.find(b"\x00", k_start)
        if k_start >= len(data) or k_end < 0:
            continue
        key = data[k_start:k_end].decode("utf-8", "replace")
        v_start = data_table_off + data_off
        v_end = min(len(data), v_start + data_len)
        raw = data[v_start:v_end]
        if data_fmt == 0x0404 and len(raw) >= 4:
            entries[key] = struct.unpack_from("<I", raw, 0)[0]
        else:
            entries[key] = raw.split(b"\x00", 1)[0].decode("utf-8", "replace")
    return entries


def sha256_file(path: str) -> str:
    h = hashlib.sha256()
    with open(path, "rb") as handle:
        for chunk in iter(lambda: handle.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def inspect_ps3_binary(path: str) -> tuple[str | None, str | None]:
    """Identify whether `path` is a PS3 SELF (EBOOT.BIN) or big-endian PPC64 ELF (EBOOT.elf)."""
    try:
        with open(path, "rb") as handle:
            hdr = handle.read(24)
    except OSError as exc:
        return None, str(exc)
    if len(hdr) < 4:
        return None, "File is too small to be a PS3 executable."
    if hdr[:4] == b"SCE\x00":
        return "SELF", None
    if hdr[:4] == b"\x7fELF":
        if len(hdr) < 20:
            return None, "Truncated ELF header."
        ei_class, ei_data = hdr[4], hdr[5]
        e_machine = struct.unpack_from(">H", hdr, 18)[0] if ei_data == 2 else struct.unpack_from("<H", hdr, 18)[0]
        if ei_class == 2 and ei_data == 2 and e_machine == 0x15:
            return "ELF", None
        return None, "ELF binary is not a 64-bit big-endian PS3 PPU executable."
    return None, "Not a PS3 EBOOT.BIN (SELF) or decrypted EBOOT.elf."


def _locate_ps3_layout(path: str) -> dict:
    """Resolve a user-supplied PS3 dump directory or EBOOT file into sfo/eboot/vfs/update paths."""
    found = {"sfo": None, "eboot": None, "vfs_root": None, "update_root": None, "hdd0_root": None}
    if os.path.isdir(path):
        # 1. Disc dump root: <path>/PS3_GAME/PARAM.SFO + PS3_GAME/USRDIR/EBOOT.{BIN,elf}
        ps3_game = os.path.join(path, "PS3_GAME")
        if os.path.isdir(ps3_game):
            found["vfs_root"] = path
            sfo = os.path.join(ps3_game, "PARAM.SFO")
            if os.path.isfile(sfo):
                found["sfo"] = sfo
            for name in ("EBOOT.BIN", "EBOOT.elf", "eboot.bin", "eboot.elf"):
                cand = os.path.join(ps3_game, "USRDIR", name)
                if os.path.isfile(cand):
                    found["eboot"] = cand
                    break
            return found

        # 2. Either PS3_GAME itself or an update directory (dev_hdd0/game/<TITLE_ID>)
        sfo = os.path.join(path, "PARAM.SFO")
        if os.path.isfile(sfo):
            found["sfo"] = sfo
        usrdir = os.path.join(path, "USRDIR")
        if os.path.isdir(usrdir):
            for name in ("EBOOT.BIN", "EBOOT.elf", "eboot.bin", "eboot.elf"):
                cand = os.path.join(usrdir, name)
                if os.path.isfile(cand):
                    found["eboot"] = cand
                    break
            base = os.path.basename(os.path.normpath(path))
            parent = os.path.dirname(os.path.normpath(path))
            if base.upper() == "PS3_GAME":
                found["vfs_root"] = parent
            elif os.path.basename(parent).lower() == "game":
                found["update_root"] = path
                found["hdd0_root"] = os.path.dirname(parent)
            else:
                found["vfs_root"] = path
            return found

        # 3. Direct folder containing EBOOT.BIN or EBOOT.elf (e.g., USRDIR or extracted/)
        for name in ("EBOOT.BIN", "EBOOT.elf", "eboot.bin", "eboot.elf"):
            cand = os.path.join(path, name)
            if os.path.isfile(cand):
                found["eboot"] = cand
                parent = os.path.dirname(os.path.normpath(path))
                if os.path.isfile(os.path.join(parent, "PARAM.SFO")):
                    found["sfo"] = os.path.join(parent, "PARAM.SFO")
                break
        return found

    if os.path.isfile(path):
        found["eboot"] = path
        parent = os.path.dirname(os.path.abspath(path))
        if os.path.basename(parent).upper() == "USRDIR":
            game_dir = os.path.dirname(parent)
            sfo = os.path.join(game_dir, "PARAM.SFO")
            if os.path.isfile(sfo):
                found["sfo"] = sfo
            if os.path.basename(game_dir).upper() == "PS3_GAME":
                found["vfs_root"] = os.path.dirname(game_dir)
            elif os.path.basename(os.path.dirname(game_dir)).lower() == "game":
                found["update_root"] = game_dir
                found["hdd0_root"] = os.path.dirname(os.path.dirname(game_dir))
            else:
                found["vfs_root"] = game_dir
        elif os.path.isfile(os.path.join(parent, "PARAM.SFO")):
            found["sfo"] = os.path.join(parent, "PARAM.SFO")
        return found

    return found


def _match_hash_in_builds(builds: dict, kind: str, digest: str):
    """Return (variant_key, build_dict) if digest matches self_sha256 or elf_sha256 in builds."""
    field = "self_sha256" if kind == "SELF" else "elf_sha256"
    low = digest.lower()
    for variant, binfo in builds.items():
        expected = binfo.get(field)
        if expected and expected.lower() == low:
            return variant, binfo
    return None, None


def check_game(path, game: dict, builds_override: dict | None = None, all_games: list | None = None) -> dict:
    """Verify a PS3 dump directory or EBOOT.BIN/EBOOT.elf for `game` (uncached)."""
    title, title_id = game["title"], game["title_id"]
    builds = builds_override or game.get("builds", {})
    others = [g for g in (all_games or GAMES) if g["id"] != game["id"]]
    info = {
        "path": path,
        "status": "missing",
        "size": None,
        "title_id": None,
        "app_ver": None,
        "region": None,
        "kind": None,
        "variant": None,
        "sha256": None,
        "eboot": None,
        "vfs_root": None,
        "update_root": None,
        "hdd0_root": None,
        "message": "Choose your %s PS3 dump folder or EBOOT.BIN / EBOOT.elf (%s)." % (title, title_id),
    }
    if not path:
        info["path"] = None
        return info
    if not os.path.exists(path):
        return dict(info, status="not_found", message="There's no folder or file at that path.")

    layout = _locate_ps3_layout(path)
    info.update(
        eboot=layout["eboot"],
        vfs_root=layout["vfs_root"],
        update_root=layout["update_root"],
        hdd0_root=layout["hdd0_root"],
    )

    # 1. Inspect PARAM.SFO when present
    if layout["sfo"]:
        try:
            sfo = parse_param_sfo(layout["sfo"])
        except (OSError, ValueError) as exc:
            return dict(info, status="unreadable", message="Couldn't read PARAM.SFO: %s" % exc)
        found_tid = str(sfo.get("TITLE_ID") or "").strip().upper()
        app_ver = str(sfo.get("APP_VER") or sfo.get("VERSION") or "").strip() or None
        sfo_title = str(sfo.get("TITLE") or "").strip()
        if found_tid:
            info["title_id"] = found_tid
            info["region"] = REGIONS.get(found_tid[:4])
        if app_ver:
            info["app_ver"] = app_ver
        if found_tid and found_tid != title_id.upper():
            other = next((g for g in others if g["title_id"].upper() == found_tid), None)
            if other:
                return dict(
                    info,
                    status="wrong_game",
                    message="This is %s (%s). %s needs %s." % (other["title"], found_tid, title, title_id),
                )
            label = "%s (%s)" % (sfo_title, found_tid) if sfo_title else found_tid
            return dict(
                info,
                status="wrong_game",
                message="This is another PS3 title: %s. %s needs %s." % (label, title, title_id),
            )

    # 2. Check executable presence & format
    eboot = layout["eboot"]
    if not eboot or not os.path.isfile(eboot):
        return dict(
            info,
            status="wrong_game",
            message="No PS3_GAME/USRDIR/EBOOT.BIN or EBOOT.elf found in that folder.",
        )

    try:
        info["size"] = os.stat(eboot).st_size
    except OSError:
        return dict(info, status="not_found", message="Couldn't access %s." % eboot)

    kind, err = inspect_ps3_binary(eboot)
    if not kind:
        return dict(info, status="unreadable", message=err)
    info["kind"] = kind

    # 3. Verify SHA-256 against recorded builds
    try:
        digest = sha256_file(eboot)
    except OSError as exc:
        return dict(info, status="unreadable", message="Couldn't read executable: %s" % exc)
    info["sha256"] = digest

    variant, binfo = _match_hash_in_builds(builds, kind, digest)
    if variant:
        info["variant"] = variant
        if not info["title_id"]:
            info["title_id"] = title_id
            info["region"] = REGIONS.get(title_id[:4])
        if not info["app_ver"] and binfo.get("app_ver"):
            info["app_ver"] = binfo["app_ver"]
        ver_note = " v%s" % info["app_ver"] if info["app_ver"] else ""
        reg_note = " (%s)" % info["region"] if info["region"] else ""
        return dict(
            info,
            status="verified",
            message="Verified: %s, %s%s %s%s." % (title, info["title_id"], ver_note, kind, reg_note),
        )

    # Check if this binary belongs to the other Venide title (e.g. bare EBOOT without PARAM.SFO)
    for other in others:
        o_var, _ = _match_hash_in_builds(other.get("builds", {}), kind, digest)
        if o_var:
            info["title_id"] = other["title_id"]
            info["region"] = REGIONS.get(other["title_id"][:4])
            return dict(
                info,
                status="wrong_game",
                message="This is %s (%s). %s needs %s." % (other["title"], other["title_id"], title, title_id),
            )

    return dict(
        info,
        status="bad_hash",
        message="This %s %s checksum doesn't match recorded %s builds (got %s...)."
        % (title, kind, title_id, digest[:12]),
    )


# ------------------------------------------------------------------ RPCS3 (a prebuilt release has it decrypt)

RPCS3_CONFIGS = ("~/.config/rpcs3", "~/.var/app/net.rpcs3.RPCS3/config/rpcs3")


def _yml_values(path: str) -> dict:
    """The top-level `key: value` lines of an RPCS3 .yml file."""
    try:
        with open(path, encoding="utf-8", errors="replace") as handle:
            pairs = re.findall(r"^([^\s#][^\n]*?):[ \t]+([^\n]+?)[ \t\r]*$", handle.read(), re.M)
    except OSError:
        return {}
    return {key.strip("\"'"): value.strip("\"'") for key, value in pairs}


def rpcs3_folders() -> list:
    """Windows has no one place for RPCS3: the folders holding rpcs3.exe, PATH's first, then where people unpack it."""
    roots = [os.environ.get(name) for name in ("USERPROFILE", "LOCALAPPDATA", "ProgramFiles")]
    roots += getattr(os, "listdrives", list)()
    roots += [os.path.join(root, sub) for root in roots if root
              for sub in ("Desktop", "Downloads", "Documents", "Programs", "Emulators", "Emulation", "Games")]
    found = [shutil.which("rpcs3")]
    for root in filter(None, roots):
        found += sorted(glob.glob(os.path.join(glob.escape(root), "*", "rpcs3.exe")))
    return list(dict.fromkeys(os.path.dirname(os.path.abspath(path)) for path in found if path))


def rpcs3_configs() -> list:
    """Each RPCS3 there may be: (the folder of its games.yml and vfs.yml, its $(EmulatorDir))."""
    if PLATFORM == "windows":
        return [(os.path.join(folder, sub), folder + os.sep) for folder in rpcs3_folders() for sub in ("config", "")]
    return [(config, config + "/") for config in map(os.path.expanduser, RPCS3_CONFIGS)]


def rpcs3_paths(title_id: str) -> dict:
    """Where RPCS3 has a title: its disc folder, installed update, dev_hdd0 and dev_flash (None when absent)."""
    found = {"disc": None, "update_eboot": None, "hdd0": None, "dev_flash": None}
    for config, emulator in rpcs3_configs():
        if not os.path.isdir(config):
            continue
        vfs = _yml_values(os.path.join(config, "vfs.yml"))
        base = vfs.get("$(EmulatorDir)") or emulator

        def mount(name):
            path = vfs.get("/%s/" % name) or "$(EmulatorDir)%s/" % name
            return os.path.abspath(path.replace("$(EmulatorDir)", base))

        disc = _yml_values(os.path.join(config, "games.yml")).get(title_id)
        update = os.path.join(mount("dev_hdd0"), "game", title_id, "USRDIR", "EBOOT.BIN")
        if not found["disc"] and disc and os.path.isdir(os.path.join(disc, "PS3_GAME")):
            found["disc"] = os.path.abspath(disc)
        if not found["update_eboot"] and os.path.isfile(update):
            found.update(update_eboot=update, hdd0=mount("dev_hdd0"))
        if not found["dev_flash"] and os.path.isdir(os.path.join(mount("dev_flash"), "sys")):
            found["dev_flash"] = mount("dev_flash")
    return found


def rpcs3_command(folder: str):
    """The command that runs RPCS3 with access to `folder`, or None when it isn't installed."""
    found = shutil.which("rpcs3")
    if found:
        return [found]
    if PLATFORM == "windows":
        return [os.path.join(place, "rpcs3.exe") for place in rpcs3_folders()][:1] or None
    if shutil.which("flatpak") and subprocess.run(
        ["flatpak", "info", "net.rpcs3.RPCS3"], capture_output=True, stdin=subprocess.DEVNULL
    ).returncode == 0:
        return ["flatpak", "run", "--env=QT_QPA_PLATFORM=offscreen", "--filesystem=" + folder, "net.rpcs3.RPCS3"]
    images = [
        path
        for place in ("~/Applications", "~/.local/bin", "~/Downloads", "~")
        for path in sorted(glob.glob(os.path.join(os.path.expanduser(place), "[Rr][Pp][Cc][Ss]3*.AppImage")))
        if os.access(path, os.X_OK)
    ]
    return images[-1:] or None


# ------------------------------------------------------------------ processes

# A release's launcher has no console on Windows: without this each console program would open one.
NO_WINDOW = {"creationflags": subprocess.CREATE_NO_WINDOW} if PLATFORM == "windows" else {}

def kill_tree(pid: int) -> None:
    if PLATFORM == "windows":
        subprocess.run(["taskkill", "/T", "/F", "/PID", str(pid)], capture_output=True, **NO_WINDOW)
    else:
        try:
            os.killpg(pid, signal.SIGKILL)
        except (ProcessLookupError, PermissionError):
            pass


def process_exe(pid: int):
    """The executable of the running process `pid`, or None."""
    if PLATFORM == "linux":
        try:
            return os.readlink("/proc/%d/exe" % pid).removesuffix(" (deleted)")
        except OSError:
            return None
    if PLATFORM != "windows":
        return None
    import ctypes
    from ctypes import wintypes

    kernel = ctypes.WinDLL("kernel32", use_last_error=True)
    kernel.OpenProcess.restype = wintypes.HANDLE
    kernel.OpenProcess.argtypes = (wintypes.DWORD, wintypes.BOOL, wintypes.DWORD)
    kernel.CloseHandle.argtypes = (wintypes.HANDLE,)
    handle = kernel.OpenProcess(0x1000, False, pid)
    if not handle:
        return None
    try:
        code, size = wintypes.DWORD(), wintypes.DWORD(32768)
        name = ctypes.create_unicode_buffer(size.value)
        if not kernel.GetExitCodeProcess(handle, ctypes.byref(code)) or code.value != 259:
            return None
        return name.value if kernel.QueryFullProcessImageNameW(handle, 0, name, ctypes.byref(size)) else None
    finally:
        kernel.CloseHandle(handle)


def same_file(a, b) -> bool:
    return bool(a and b) and os.path.normcase(os.path.realpath(a)) == os.path.normcase(os.path.realpath(b))


def read_pid(path: str):
    try:
        with open(path, encoding="ascii") as handle:
            return int(handle.read())
    except (OSError, ValueError):
        return None


def write_pid(path: str, pid) -> None:
    """Records a process another launcher run must know about; None forgets it."""
    try:
        if pid is None:
            os.unlink(path)
        else:
            os.makedirs(os.path.dirname(path), exist_ok=True)
            with open(path, "w", encoding="ascii") as handle:
                handle.write(str(pid))
    except OSError:
        pass


def group_flags() -> dict:
    if PLATFORM == "windows":
        return {"creationflags": subprocess.CREATE_NEW_PROCESS_GROUP}
    return {"start_new_session": True}


def open_with_os(path: str) -> None:
    if PLATFORM == "windows":
        os.startfile(path)  # noqa: S606
    else:
        subprocess.Popen(
            ["open" if sys.platform == "darwin" else "xdg-open", path],
            stdin=subprocess.DEVNULL,
            stdout=subprocess.DEVNULL,
            stderr=subprocess.DEVNULL,
            start_new_session=True,
        )


def pick_path(title: str, mode: str = "folder"):
    """Native folder or EBOOT file picker, or None if cancelled / unavailable."""
    if PLATFORM == "windows":
        if mode == "file":
            script = (
                "Add-Type -AssemblyName System.Windows.Forms;"
                "$o = New-Object System.Windows.Forms.Form -Property @{TopMost=$true};"
                "$d = New-Object System.Windows.Forms.OpenFileDialog;"
                "$d.Title = '%s';"
                "$d.Filter = 'PS3 executables (EBOOT.BIN;EBOOT.elf;*.bin;*.elf)|EBOOT.BIN;EBOOT.elf;*.bin;*.elf|All files (*.*)|*.*';"
                "if ($d.ShowDialog($o) -eq 'OK') { [Console]::OutputEncoding = [Text.Encoding]::UTF8;"
                " [Console]::Out.Write($d.FileName) }" % title.replace("'", "''")
            )
        else:
            script = (
                "Add-Type -AssemblyName System.Windows.Forms;"
                "$o = New-Object System.Windows.Forms.Form -Property @{TopMost=$true};"
                "$d = New-Object System.Windows.Forms.FolderBrowserDialog;"
                "$d.Description = '%s';"
                "if ($d.ShowDialog($o) -eq 'OK') { [Console]::OutputEncoding = [Text.Encoding]::UTF8;"
                " [Console]::Out.Write($d.SelectedPath) }" % title.replace("'", "''")
            )
        commands = [["powershell", "-NoProfile", "-STA", "-Command", script]]
        extra = {"creationflags": subprocess.CREATE_NO_WINDOW}
    elif PLATFORM == "macos":
        if mode == "file":
            as_cmd = 'POSIX path of (choose file with prompt "%s")' % title.replace('"', '\\"')
        else:
            as_cmd = 'POSIX path of (choose folder with prompt "%s")' % title.replace('"', '\\"')
        commands = [["osascript", "-e", as_cmd]]
        extra = {}
    else:
        if mode == "file":
            commands = [
                [
                    "zenity", "--file-selection", "--title=" + title,
                    "--file-filter=PS3 EBOOT | EBOOT.BIN EBOOT.elf *.bin *.BIN *.elf *.ELF",
                ],
                [
                    "kdialog", "--getopenfilename", os.path.expanduser("~"),
                    "EBOOT.BIN EBOOT.elf *.bin *.elf|PS3 EBOOT", "--title", title,
                ],
            ]
        else:
            commands = [
                ["zenity", "--file-selection", "--directory", "--title=" + title],
                ["kdialog", "--getexistingdirectory", os.path.expanduser("~"), "--title", title],
            ]
        extra = {}

    for command in commands:
        if not shutil.which(command[0]):
            continue
        result = subprocess.run(command, capture_output=True, stdin=subprocess.DEVNULL, **extra)
        chosen = result.stdout.decode("utf-8", "surrogateescape").strip("\r\n")
        return chosen if result.returncode == 0 and chosen else None
    return None


def default_data_dir(exe: str) -> str:
    """Where Venide keeps pc_settings.ini and shared saves (matching venide_main.cpp)."""
    env = os.environ.get("RECOMPLAUNCHER_DATA")
    if env:
        return env
    if PLATFORM == "windows":
        return os.path.dirname(exe)
    if os.environ.get("XDG_DATA_HOME"):
        return os.path.join(os.environ["XDG_DATA_HOME"], "venide")
    if os.environ.get("HOME"):
        return os.path.join(os.environ["HOME"], ".local", "share", "venide")
    return os.path.dirname(exe)


# ------------------------------------------------------------------ the launcher

class Launcher:
    def __init__(self, repo: str = REPO, exe: str = None, data: str = None, release: bool = None):
        self.repo = os.path.abspath(repo)
        self.build_script = os.path.join(self.repo, "scripts", "build_venide.py")
        self.release = not os.path.isfile(self.build_script) if release is None else bool(release)
        self.exe = os.path.abspath(
            exe or os.path.join(self.repo, EXE_NAME if self.release else os.path.join("build", EXE_NAME))
        )
        self.folder = os.path.abspath(data or default_data_dir(self.exe))
        self.ui = os.path.join(HERE, "ui")
        # A release's own folder may be read-only (an AppImage).
        self.work = os.path.join(self.folder, "launcher") if self.release else os.path.join(self.repo, "build", "launcher")
        self.build_log = os.path.join(self.work, "build.log")
        self.state_file = os.path.join(self.work, "state.json")
        self.build_pid = os.path.join(self.work, "build.pid")
        self.game_pid = os.path.join(self.work, "game.pid")
        self.game_log = os.path.join(self.folder, "venide.log")

        # Load per-game metadata from games/<id>/game.json when in a source checkout.
        self.meta = {}
        self.games = []
        for base in GAMES:
            g = dict(base)
            g["builds"] = {k: dict(v) for k, v in base["builds"].items()}
            try:
                with open(os.path.join(self.repo, "games", g["id"], "game.json"), encoding="utf-8") as handle:
                    meta = json.load(handle)
                self.meta[g["id"]] = meta
                if isinstance(meta.get("builds"), dict):
                    g["builds"] = meta["builds"]
                if meta.get("target_build"):
                    g["target_build"] = meta["target_build"]
            except (OSError, ValueError):
                self.meta[g["id"]] = {}
            self.games.append(g)

        self.version = next((m["version"] for m in self.meta.values() if m.get("version")), "0.1.0-dev")
        with open(os.path.join(HERE, "settings.json"), encoding="utf-8") as handle:
            self.catalog = json.load(handle)

        self.lock = threading.RLock()
        self.chosen = {}                # gid -> last path set this run
        self.game_cache = {}
        self.list_cache = (None, set())
        self.game_proc = None
        self.game_running_id = None
        self.last_exit = None

        # Build state
        self.steps = None
        self.seconds = [None] * len(STEPS)
        self.current = None
        self.log = collections.deque(maxlen=LOG_LINES)
        self.error = None
        self.started = self.finished = self.began = None
        self.building = False
        self.stopping = False
        self.proc = None

    # -- helpers

    def _game_entry(self, gid: str):
        return next((g for g in self.games if g["id"] == gid), None)

    @property
    def settings_path(self) -> str:
        return os.path.join(self.folder, "pc_settings.ini")

    @property
    def saves_dir(self) -> str:
        return os.path.join(self.folder, "saves")

    def _game_binary(self, gid: str) -> str:
        g = self._game_entry(gid)
        return os.path.join(os.path.dirname(self.exe), g["binary_stem"] + EXE_EXT)

    def _default_source_path(self, gid: str):
        """Auto-detect local RPCS3 dump from games/<id>/game.json if present on disk."""
        if self.release:
            found = rpcs3_paths(self._game_entry(gid)["title_id"])
            return found["update_eboot"] or found["disc"]
        meta = self.meta.get(gid) or {}
        builds = meta.get("builds") or {}
        target = meta.get("target_build")
        candidates = []
        if target and target in builds:
            b = builds[target]
            if b.get("source_eboot"):
                candidates.append(b["source_eboot"])
            if b.get("vfs_root"):
                candidates.append(b["vfs_root"])
        for b in builds.values():
            if b.get("source_eboot"):
                candidates.append(b["source_eboot"])
            if b.get("vfs_root"):
                candidates.append(b["vfs_root"])
        for raw in candidates:
            expanded = os.path.abspath(os.path.expanduser(raw))
            if os.path.exists(expanded):
                return expanded
        return None

    def _resolve_vfs_and_hdd0(self, gid: str, info: dict) -> tuple[str | None, str | None]:
        """Determine PS3_VFS_ROOT and PS3_HDD0_ROOT for a verified game entry."""
        vfs = info.get("vfs_root")
        hdd0 = info.get("hdd0_root")
        g = self._game_entry(gid)
        variant = info.get("variant") or g.get("target_build")
        binfo = g["builds"].get(variant, {}) if variant else {}
        if not vfs and binfo.get("vfs_root"):
            cand = os.path.abspath(os.path.expanduser(binfo["vfs_root"]))
            if os.path.isdir(cand):
                vfs = cand
        if not hdd0 and binfo.get("update_root"):
            upd = os.path.abspath(os.path.expanduser(binfo["update_root"]))
            cand_hdd0 = os.path.dirname(os.path.dirname(upd))
            if os.path.isdir(cand_hdd0):
                hdd0 = cand_hdd0
        return vfs, hdd0

    def game_dump(self, gid: str) -> dict:
        g = self._game_entry(gid)
        path = self.chosen.get(gid)
        if path is None:
            saved = read_settings(self.settings_path).get(g["setting"])
            path = os.path.abspath(os.path.expanduser(saved)) if saved else None
        if not path:
            path = self._default_source_path(gid)
        path = os.path.abspath(path) if path else None
        cache_key = None
        if path and os.path.exists(path):
            layout = _locate_ps3_layout(path)
            probe = layout["eboot"] or path
            try:
                st = os.stat(probe)
                cache_key = (gid, path, probe, st.st_size, st.st_mtime_ns)
            except OSError:
                cache_key = None
        if cache_key and cache_key in self.game_cache:
            return dict(self.game_cache[cache_key])
        info = check_game(path, g, builds_override=g["builds"], all_games=self.games)
        if self.release and info["status"] == "verified":
            info = self._complete_dump(g, info)
        elif info["status"] == "verified":
            vfs, hdd0 = self._resolve_vfs_and_hdd0(gid, info)
            info["vfs_root"] = vfs
            info["hdd0_root"] = hdd0
        if cache_key:
            self.game_cache[cache_key] = info
        return dict(info)

    def _complete_dump(self, g: dict, info: dict) -> dict:
        """A release runs one version of the executable and needs the disc's data too: find the
        half the player didn't choose where RPCS3 has it."""
        target = g["target_build"]
        version, rpcs3 = g["builds"][target]["app_ver"], rpcs3_paths(g["title_id"])
        disc = info["vfs_root"] if info["vfs_root"] and os.path.isdir(os.path.join(info["vfs_root"], "PS3_GAME")) else None
        if info["variant"] != target:
            update = check_game(rpcs3["update_eboot"], g, builds_override=g["builds"], all_games=self.games)
            if update["variant"] != target:
                return dict(info, status="needs_update", message=(
                    "This is version %s. Venide needs update %s: install it in RPCS3, then check again."
                    % (info["app_ver"], version)))
            info = dict(update, path=info["path"])
        disc = disc or rpcs3["disc"]
        if not disc:
            return dict(info, status="needs_disc", message=(
                "Update %s is here, but not the disc's data. Choose your %s disc folder (the one holding PS3_GAME)."
                % (version, g["title"])))
        hdd0 = info["hdd0_root"] or rpcs3["hdd0"]
        if not hdd0:
            return dict(info, status="needs_update", message=(
                "Venide also needs the data of update %s: install it in RPCS3, then check again." % version))
        return dict(info, vfs_root=disc, hdd0_root=hdd0, dev_flash=rpcs3["dev_flash"])

    def _decrypt(self, gid: str) -> None:
        """Release: decrypt a copy of the verified EBOOT.BIN with the player's RPCS3, once."""
        dump, elf = self.game_dump(gid), self._extracted_elf(gid)
        if dump["status"] != "verified" or dump["kind"] == "ELF" or os.path.isfile(elf):
            return
        folder = os.path.dirname(elf)
        command = rpcs3_command(folder)
        if not command:
            raise ApiError(409, "RPCS3 is needed once, to decrypt EBOOT.BIN. Install it, or choose a decrypted EBOOT.elf.")
        os.makedirs(folder, exist_ok=True)
        with tempfile.TemporaryDirectory(dir=folder) as work:
            shutil.copyfile(dump["eboot"], os.path.join(work, "EBOOT.BIN"))
            try:
                done = subprocess.run(
                    command + ["--decrypt", os.path.join(work, "EBOOT.BIN")],
                    env=dict(os.environ, QT_QPA_PLATFORM="offscreen"),
                    stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=120,
                )
                print(done.stdout.decode("utf-8", "replace"), flush=True)
            except (OSError, subprocess.TimeoutExpired) as exc:
                raise ApiError(500, "RPCS3 couldn't decrypt EBOOT.BIN: %s" % exc)
            made = os.path.join(work, "EBOOT.elf")
            expected = self._game_entry(gid)["builds"][dump["variant"]]["elf_sha256"]
            if not os.path.isfile(made) or sha256_file(made) != expected:
                raise ApiError(500, "RPCS3 couldn't decrypt EBOOT.BIN. Start RPCS3 once and check the game runs there.")
            os.replace(made, elf)

    def built_games(self) -> set:
        """Games with a built per-game executable beside `venide` (via --list-games or file probe)."""
        if not os.path.isfile(self.exe):
            return set()
        stamps = []
        for p in [self.exe] + [self._game_binary(gid) for gid in GAME_IDS]:
            try:
                st = os.stat(p)
                stamps.append((p, st.st_mtime_ns, st.st_size))
            except OSError:
                stamps.append((p, None, None))
        stamp = tuple(stamps)
        if self.list_cache[0] != stamp:
            found = set()
            try:
                proc = subprocess.run(
                    [self.exe, "--list-games"],
                    capture_output=True,
                    timeout=15,
                    stdin=subprocess.DEVNULL,
                    **NO_WINDOW,
                )
                if proc.returncode == 0:
                    out = proc.stdout.decode("utf-8", "replace")
                    for line in out.splitlines():
                        parts = line.split("\t")
                        if len(parts) >= 4 and parts[0] in GAME_IDS and parts[3].strip() == "1":
                            found.add(parts[0])
            except (OSError, subprocess.SubprocessError):
                pass
            if not found:
                for gid in GAME_IDS:
                    if os.path.isfile(self._game_binary(gid)):
                        found.add(gid)
            self.list_cache = (stamp, found)
        return set(self.list_cache[1])

    def _extracted_elf(self, gid: str) -> str:
        if self.release:
            return os.path.join(self.folder, "games", gid, "EBOOT.elf")
        return os.path.join(self.repo, "games", gid, "extracted", "EBOOT.elf")

    @property
    def game_running(self) -> bool:
        if self.game_proc is not None and self.game_proc.poll() is None:
            return True
        pid = read_pid(self.game_pid)
        if pid is None:
            return False
        exe = process_exe(pid)
        if not exe:
            return False
        games = [self._game_binary(g) for g in GAME_IDS]
        games += [os.path.splitext(g)[0] + "-avx512" + EXE_EXT for g in games]  # venide's pick on newer processors
        return any(same_file(exe, path) for path in [self.exe] + games)

    def settings_object(self) -> dict:
        return {
            "path": self.settings_path,
            "values": read_settings(self.settings_path),
            "locked": self.game_running,
        }

    def command(self, gid: str, dump: dict) -> list:
        """Build the command to launch `gid` via the unified `venide` binary."""
        cmd = [self.exe, "--title", gid, "--data", self.folder]
        if dump.get("vfs_root"):
            cmd += ["--vfs", dump["vfs_root"]]
        if dump.get("hdd0_root"):
            cmd += ["--hdd0", dump["hdd0_root"]]
        elf = None
        if dump.get("kind") == "ELF" and dump.get("eboot"):
            elf = dump["eboot"]
        elif os.path.isfile(self._extracted_elf(gid)):
            elf = self._extracted_elf(gid)
        if elf:
            cmd += ["--eboot", elf]
        return cmd

    def _dumps(self) -> dict:
        return {g["id"]: self.game_dump(g["id"]) for g in self.games}

    def _build_games(self, dumps: dict) -> list:
        return [gid for gid in GAME_IDS if dumps[gid]["status"] == "verified"]

    def _stamp(self, dumps: dict):
        stamp = {}
        for gid in self._build_games(dumps):
            eboot = dumps[gid].get("eboot")
            try:
                st = os.stat(eboot)
                stamp[gid] = {
                    "eboot": eboot,
                    "size": st.st_size,
                    "mtime": st.st_mtime,
                    "variant": dumps[gid].get("variant"),
                }
            except (OSError, TypeError):
                return None
        return stamp or None

    def _done(self, dumps: dict) -> list:
        try:
            with open(self.state_file, encoding="utf-8") as handle:
                saved = json.load(handle)
            return saved["done"] if saved.get("games") == self._stamp(dumps) else []
        except (OSError, ValueError, KeyError, TypeError):
            return []

    def _save_done(self, dumps: dict, done: list) -> None:
        os.makedirs(self.work, exist_ok=True)
        with open(self.state_file, "w", encoding="utf-8") as handle:
            json.dump({"games": self._stamp(dumps), "done": done}, handle, indent=1)

    def build_object(self, dumps: dict) -> dict:
        with self.lock:
            if self.steps is None:
                done = self._done(dumps)
                statuses = ["done" if s[0] in done else "waiting" for s in STEPS]
            else:
                statuses = list(self.steps)
            total = sum(s[2] for s in STEPS)
            percent = int(100 * sum(s[2] for s, st in zip(STEPS, statuses) if st == "done") / total)
            try:
                built_at = os.stat(self.exe).st_mtime
            except OSError:
                built_at = None
            end = time.time() if self.building else self.finished
            seconds = list(self.seconds)
            if self.building and self.current is not None:
                seconds[self.current] = round(time.time() - self.began, 1)
            return {
                "exe": self.exe,
                "exists": built_at is not None,
                "built_at": built_at,
                "running": self.building,
                "games": self._build_games(dumps),
                "steps": [
                    {"id": s[0], "name": s[1], "status": st, "seconds": sec}
                    for s, st, sec in zip(STEPS, statuses, seconds)
                ],
                "current": self.current,
                "percent": percent,
                "log": list(self.log)[-60:],
                "error": self.error,
                "elapsed": end - self.started if self.started and end else None,
                "log_path": self.build_log,
            }

    def _poll_game(self) -> None:
        proc = self.game_proc
        if proc is not None and proc.poll() is not None and self.game_running_id:
            game = self._game_entry(self.game_running_id)
            code = proc.returncode
            self.last_exit = {
                "game": game["id"],
                "code": code,
                "message": exit_message(game, code)
                or (
                    None
                    if code == 0
                    else "%s stopped with exit code %s. Its log says why." % (game["title"], code)
                ),
            }
            self.game_running_id = None
            write_pid(self.game_pid, None)

    def state(self) -> dict:
        with self.lock:
            self._poll_game()
        dumps = self._dumps()
        settings = self.settings_object()
        build = self.build_object(dumps)
        built = self.built_games() if build["exists"] else set()
        running = self.game_running
        idle = not build["running"] and not running
        games_out = []
        for g in self.games:
            dump = dumps[g["id"]]
            # (a release decrypts when the game is first started)
            has_elf = self.release or (dump.get("kind") == "ELF" and bool(dump.get("eboot"))) or os.path.isfile(
                self._extracted_elf(g["id"])
            )
            games_out.append(
                {
                    "id": g["id"],
                    "title": g["title"],
                    "short": g["short"],
                    "serial": g["serial"],
                    "title_id": g["title_id"],
                    "binary": g["binary_stem"] + EXE_EXT,
                    "dump": dump,
                    "built": g["id"] in built,
                    "has_elf": has_elf,
                    "ready": idle and g["id"] in built and dump["status"] == "verified" and has_elf,
                    "command": self.command(g["id"], dump),
                }
            )
        last = settings["values"].get("last_game")
        return {
            "mode": "release" if self.release else "dev",
            "app": {"title": "Venide", "codename": "VENIDE", "version": self.version},
            "platform": PLATFORM,
            "games": games_out,
            "last_game": last if last in GAME_IDS else None,
            "build": build,
            "settings": settings,
            "catalog": self.catalog,
            "data_dir": self.folder,
            "saves_dir": self.saves_dir,
            "game_running": running,
            "running_game": self.game_running_id if running else None,
            "last_exit": self.last_exit,
            "ready": any(g["ready"] for g in games_out),
        }

    # -- API actions

    def _game(self, body: dict) -> dict:
        game = self._game_entry(body.get("game"))
        if game is None:
            raise ApiError(400, "Pick a game: %s." % " or ".join(repr(g) for g in GAME_IDS))
        return game

    def set_game(self, body: dict) -> dict:
        game = self._game(body)
        path = body.get("path")
        if not isinstance(path, str) or not path.strip():
            raise ApiError(400, "Give the path to your %s PS3 dump folder or EBOOT." % game["title"])
        path = os.path.abspath(os.path.expanduser(path.strip()))
        if any(c in path for c in "\r\n\0"):
            raise ApiError(400, "A path must be one line of text.")
        with self.lock:
            if self.game_running:
                raise ApiError(409, "Close the game before changing its dump path.")
            self.chosen[game["id"]] = path
            self.game_cache.clear()
        dump = self.game_dump(game["id"])
        if dump["status"] == "verified":
            self._store({game["setting"]: path})
        return {"game": game["id"], "dump": dump}

    def _store(self, changes: dict) -> dict:
        """Read-modify-write pc_settings.ini; a None value removes its key."""
        with self.lock:
            if self.game_running:
                raise ApiError(409, "The game is running and keeps its own copy of the settings. Close it first.")
            values = read_settings(self.settings_path)
            for key, value in changes.items():
                if value is None:
                    values.pop(key, None)
                else:
                    values[key] = value
            write_settings(self.settings_path, values)
            return self.settings_object()

    def set_setting(self, body: dict) -> dict:
        key, value = body.get("key"), body.get("value")
        validate(self.catalog, key, value)
        return {"settings": self._store({key: _trim(value) if value is not None else None})}

    def defaults(self, body: dict) -> dict:
        tab = next((t for t in self.catalog["tabs"] if t["id"] == body.get("tab")), None)
        if tab is None:
            raise ApiError(400, "There's no settings tab called %r." % (body.get("tab"),))
        return {"settings": self._store({row["key"]: None for row in tab["rows"] if "screen" not in row})}

    def commands(self, dumps: dict) -> dict:
        """Step commands driving scripts/build_venide.py for every game with a verified dump."""
        games = self._build_games(dumps)
        vals = read_settings(self.settings_path)
        want_vulkan = vals.get("build_vulkan", "on") != "off"
        want_spu = vals.get("build_spu", "on") != "off"
        base = [sys.executable, self.build_script]

        decrypt_cmds = []
        analyze_cmds = []
        lift_cmds = []
        for gid in games:
            d = dumps[gid]
            var = d.get("variant") or self._game_entry(gid).get("target_build")
            var_args = ["--variant", var] if var else []
            eboot_args = ["--eboot", d["eboot"]] if d.get("eboot") else []
            decrypt_cmds.append(base + ["decrypt", "--game", gid] + var_args + eboot_args)
            analyze_cmds.append(base + ["analyze", "--game", gid] + var_args)
            lift_cmds.append(base + ["lift", "--game", gid] + var_args + (["--spu"] if want_spu else []))

        build_target = "both" if len(games) == len(GAME_IDS) else games[0]
        compile_cmd = base + ["build", "--game", build_target]
        if PLATFORM == "linux" and want_vulkan:
            compile_cmd.append("--vulkan")

        return {
            "decrypt": decrypt_cmds,
            "analyze": analyze_cmds,
            "lift": lift_cmds,
            "compile": [compile_cmd],
        }

    def start_build(self, body: dict) -> dict:
        if self.release:
            raise ApiError(409, "This is a prebuilt release; building is not needed.")
        start = body.get("from", "start")
        if start not in ("start", "resume"):
            raise ApiError(400, 'Start the build from "start" or "resume".')
        with self.lock:
            if self.building:
                raise ApiError(409, "A build is already running.")
            if self.game_running:
                raise ApiError(409, "Close the game before building.")
            dumps = self._dumps()
            if not self._build_games(dumps):
                raise ApiError(400, "Choose a verified PS3 dump for Armored Core V or Verdict Day first.")
            self._stop_orphan()
            done = self._done(dumps) if start == "resume" else []
            first = next((i for i, s in enumerate(STEPS) if s[0] not in done), 0)
            if first == 0:
                done = []
            self._save_done(dumps, done)
            self.steps = ["done" if i < first else "waiting" for i in range(len(STEPS))]
            self.seconds = [None] * len(STEPS)
            self.log.clear()
            self.error = self.finished = None
            self.started = time.time()
            self.building, self.stopping = True, False
        threading.Thread(target=self._build, args=(first, dumps, done), daemon=True).start()
        return {"ok": True}

    def _stop_orphan(self) -> None:
        pid = read_pid(self.build_pid)
        if pid is None:
            return
        leader = process_exe(pid)
        if leader is not None:
            ours = same_file(leader, sys.executable)
        else:
            try:
                os.killpg(pid, 0)
                ours = PLATFORM == "linux"
            except (OSError, AttributeError):
                ours = False
        if ours:
            kill_tree(pid)
        write_pid(self.build_pid, None)

    def _line(self, text: str, log) -> None:
        self.log.append(text)
        log.write(text + "\n")
        log.flush()

    def _build(self, first: int, dumps: dict, done: list) -> None:
        try:
            self._run_steps(first, dumps, done)
        except Exception as exc:
            traceback.print_exc()
            with self.lock:
                self.error = "The build stopped on an error in the launcher: %s" % exc
                if self.current is not None:
                    self.steps[self.current] = "failed"
                self.building, self.current, self.finished = False, None, time.time()

    def _run_steps(self, first: int, dumps: dict, done: list) -> None:
        os.makedirs(self.work, exist_ok=True)
        env = dict(os.environ, PYTHONUNBUFFERED="1", PYTHONIOENCODING="utf-8")
        step_cmds = self.commands(dumps)
        with open(self.build_log, "a", encoding="utf-8", errors="backslashreplace") as log:
            self._line(
                "=== %s: build %s from %s ==="
                % (time.strftime("%Y-%m-%d %H:%M:%S"), " + ".join(self._build_games(dumps)), STEPS[first][1]),
                log,
            )
            for i in range(first, len(STEPS)):
                step_id, name, _ = STEPS[i]
                with self.lock:
                    if self.stopping:
                        self.steps[i] = "stopped"
                        break
                    self.current, self.steps[i] = i, "running"
                    began = self.began = time.time()
                why = None
                code = 0
                self._line("--- %s" % name, log)
                try:
                    if step_id == "verify":
                        for gid in self._build_games(dumps):
                            g = self._game_entry(gid)
                            checked = check_game(dumps[gid]["path"], g, builds_override=g["builds"], all_games=self.games)
                            self._line(checked["message"], log)
                            if checked["status"] != "verified":
                                code, why = 1, checked["message"]
                                break
                    else:
                        for cmd in step_cmds[step_id]:
                            with self.lock:
                                if self.stopping:
                                    break
                            self._line("$ " + subprocess.list2cmdline(cmd), log)
                            proc = subprocess.Popen(
                                cmd,
                                cwd=self.repo,
                                env=env,
                                stdin=subprocess.DEVNULL,
                                stdout=subprocess.PIPE,
                                stderr=subprocess.STDOUT,
                                text=True,
                                encoding="utf-8",
                                errors="replace",
                                **group_flags(),
                            )
                            with self.lock:
                                self.proc = proc
                                write_pid(self.build_pid, proc.pid)
                                if self.stopping:
                                    kill_tree(proc.pid)
                            with proc.stdout:
                                for line in proc.stdout:
                                    self._line(line.rstrip("\n"), log)
                            code = proc.wait()
                            write_pid(self.build_pid, None)
                            if code != 0:
                                break
                except OSError as exc:
                    self._line(str(exc), log)
                    code = -1
                with self.lock:
                    self.proc = None
                    self.seconds[i] = round(time.time() - began, 1)
                    if self.stopping:
                        self.steps[i] = "stopped"
                        self._line("--- stopped", log)
                        break
                    if code != 0:
                        self.steps[i] = "failed"
                        self.error = why or "%s failed (exit code %s). The log's last lines say why." % (name, code)
                        self._line("--- " + self.error, log)
                        break
                    self.steps[i] = "done"
                    done.append(step_id)
                    self._save_done(dumps, done)
            with self.lock:
                if self.steps[-1] == "done":
                    self._line("=== built %s ===" % self.exe, log)
                self.building = False
                self.current = None
                self.finished = time.time()

    def stop_build(self, body: dict = None) -> dict:
        with self.lock:
            if not self.building:
                raise ApiError(409, "No build is running.")
            self.stopping = True
            if self.proc is not None:
                kill_tree(self.proc.pid)
        return {"ok": True}

    def play(self, body: dict) -> dict:
        game = self._game(body)
        with self.lock:
            if self.release:
                self._decrypt(game["id"])
            state = self.state()
            entry = next(g for g in state["games"] if g["id"] == game["id"])
            if not entry["ready"]:
                why = (
                    "The game is already running." if state["game_running"]
                    else "A build is running." if state["build"]["running"]
                    else "Build the port first." if not state["build"]["exists"]
                    else "Choose a verified %s PS3 dump first." % game["title"]
                    if entry["dump"]["status"] != "verified"
                    else "This build doesn't include %s. Build it in ASSEMBLY." % game["title"]
                    if not entry["built"]
                    else "Decrypt %s EBOOT.BIN first (run ASSEMBLY build)." % game["title"]
                )
                raise ApiError(409, why)
            changes = {"last_game": game["id"]}
            if state["settings"]["values"].get(game["setting"]) != entry["dump"]["path"]:
                changes[game["setting"]] = entry["dump"]["path"]
            self._store(changes)
            if PLATFORM == "windows":
                # (a console no one sees, shared with the game: detached, the game would open its own)
                flags = {"creationflags": subprocess.CREATE_NO_WINDOW | subprocess.CREATE_NEW_PROCESS_GROUP}
            else:
                flags = {"start_new_session": True}
            os.makedirs(self.folder, exist_ok=True)
            os.makedirs(self.saves_dir, exist_ok=True)
            env = dict(os.environ)
            if entry["dump"].get("dev_flash"):
                env.setdefault("PS3_DEV_FLASH", entry["dump"]["dev_flash"])
            with open(self.game_log, "wb") as log:
                self.game_proc = subprocess.Popen(
                    entry["command"],
                    cwd=self.folder if self.release else os.path.dirname(self.exe),
                    env=env,
                    stdin=subprocess.DEVNULL,
                    stdout=log,
                    stderr=subprocess.STDOUT,
                    **flags,
                )
            self.game_running_id = game["id"]
            self.last_exit = None
            write_pid(self.game_pid, self.game_proc.pid)
        return {"ok": True, "command": entry["command"]}

    def open(self, body: dict) -> dict:
        what = body.get("what")
        if what in ("settings_folder", "saves"):
            path = self.folder if what == "settings_folder" else self.saves_dir
            os.makedirs(path, exist_ok=True)
        elif what in ("log", "build_log"):
            path = self.game_log if what == "log" else self.build_log
            if not os.path.exists(path):
                raise ApiError(404, "There's no log there yet.")
        else:
            raise ApiError(400, "The launcher can open the data folder, the saves folder, or a log.")
        open_with_os(path)
        return {"ok": True}

    def browse(self, body: dict) -> dict:
        game = self._game(body)
        mode = body.get("mode", "folder")
        if mode not in ("folder", "file"):
            raise ApiError(400, 'Browse mode must be "folder" or "file".')
        prompt = (
            "Choose your %s EBOOT.BIN or EBOOT.elf" % game["title"]
            if mode == "file"
            else "Choose your %s PS3 dump folder" % game["title"]
        )
        return {"game": game["id"], "path": pick_path(prompt, mode=mode)}


# ------------------------------------------------------------------ HTTP

ROUTES = {
    ("GET", "/api/state"): lambda launcher, body: launcher.state(),
    ("POST", "/api/game"): Launcher.set_game,
    ("POST", "/api/game/browse"): Launcher.browse,
    ("POST", "/api/build"): Launcher.start_build,
    ("POST", "/api/build/stop"): Launcher.stop_build,
    ("POST", "/api/settings"): Launcher.set_setting,
    ("POST", "/api/settings/defaults"): Launcher.defaults,
    ("POST", "/api/play"): Launcher.play,
    ("POST", "/api/open"): Launcher.open,
    ("POST", "/api/exit"): lambda launcher, body: {"ok": True},
}


class Handler(http.server.BaseHTTPRequestHandler):
    server_version = "Affogato"
    timeout = 30

    def log_message(self, format, *args):  # noqa: A002
        pass

    def do_GET(self):
        self.handle_request("GET")

    def do_POST(self):
        self.handle_request("POST")

    def send(self, status: int, data: bytes, content_type: str) -> None:
        self.send_response(status)
        self.send_header("Content-Type", content_type)
        self.send_header("Content-Length", str(len(data)))
        self.send_header("Cache-Control", "no-store")
        self.send_header("X-Content-Type-Options", "nosniff")
        self.end_headers()
        if self.command != "HEAD":
            self.wfile.write(data)

    def send_json(self, status: int, payload: dict) -> None:
        self.send(status, json.dumps(payload).encode("utf-8"), "application/json")

    def handle_request(self, method: str) -> None:
        server = self.server
        port = server.server_address[1]
        if self.headers.get("Host", "") not in ("127.0.0.1:%d" % port, "localhost:%d" % port):
            return self.send_json(403, {"error": "This launcher only answers on localhost."})
        path = self.path.split("?", 1)[0]
        if path.startswith("/api/"):
            token = self.headers.get("X-Affogato-Token", "").encode("utf-8", "surrogateescape")
            if not hmac.compare_digest(token, server.token.encode()):
                return self.send_json(403, {"error": "Missing or wrong launcher token."})
            route = ROUTES.get((method, path))
            if route is None:
                return self.send_json(404, {"error": "There's no such API call."})
            try:
                body = self.read_body() if method == "POST" else {}
                payload = route(server.launcher, body)
                self.send_json(200, payload)
            except ApiError as exc:
                return self.send_json(exc.status, {"error": exc.message})
            except Exception:
                traceback.print_exc()
                return self.send_json(500, {"error": "The launcher hit an error. Its console says more."})
            if path == "/api/exit":
                server.exit.set()
                threading.Thread(target=server.shutdown, daemon=True).start()
            return None
        static = server.static.get(path) if method == "GET" else None
        if static is None:
            return self.send_json(404, {"error": "Not found."})
        file, content_type = static
        try:
            with open(file, "rb") as handle:
                data = handle.read()
        except OSError:
            return self.send_json(404, {"error": "Not found."})
        if content_type.startswith("text/html"):
            data = data.replace(b"{{TOKEN}}", server.token.encode())
        return self.send(200, data, content_type)

    def read_body(self) -> dict:
        try:
            length = int(self.headers.get("Content-Length", "0"))
        except ValueError:
            raise ApiError(400, "Bad Content-Length.")
        if length < 0 or length > MAX_BODY:
            raise ApiError(413, "The request is too large.")
        try:
            body = json.loads(self.rfile.read(length) or b"{}")
        except (ValueError, RecursionError):
            raise ApiError(400, "The request isn't valid JSON.")
        if not isinstance(body, dict):
            raise ApiError(400, "The request must be a JSON object.")
        return body


def _first_existing(*candidates: tuple[str, str]) -> tuple[str, str]:
    for path, mime in candidates:
        if os.path.isfile(path):
            return path, mime
    return candidates[-1]


def make_server(launcher: Launcher, port: int = 0) -> http.server.ThreadingHTTPServer:
    server = http.server.ThreadingHTTPServer(("127.0.0.1", port), Handler)
    server.daemon_threads = True
    server.launcher = launcher
    server.token = secrets.token_urlsafe(24)
    server.exit = threading.Event()
    index = (os.path.join(launcher.ui, "index.html"), "text/html; charset=utf-8")
    patch = _first_existing(
        (os.path.join(launcher.repo, "docs", "brand", "patch", "venide-patch-512.png"), "image/png"),
        (os.path.join(launcher.repo, "assets", "venide-patch.png"), "image/png"),
    )
    icon = _first_existing(
        (os.path.join(launcher.repo, "assets", "icon.png"), "image/png"),
        (os.path.join(launcher.repo, "assets", "icon.svg"), "image/svg+xml"),
        (os.path.join(launcher.repo, "assets", "venide-patch.png"), "image/png"),
    )
    server.static = {
        "/": index,
        "/index.html": index,
        "/patch.png": patch,
        "/icon": icon,
        "/icon.png": icon,
    }
    server.static.update({"/fonts/" + f: (os.path.join(launcher.ui, "fonts", f), "font/woff2") for f in FONTS})
    return server


def find_browser():
    """A Chromium-family browser (for its --app window), or None."""
    for name in (
        "chromium",
        "chromium-browser",
        "google-chrome",
        "google-chrome-stable",
        "brave",
        "brave-browser",
        "microsoft-edge",
        "microsoft-edge-stable",
        "msedge",
    ):
        found = shutil.which(name)
        if found:
            return found
    if PLATFORM == "windows":
        for root in filter(
            None,
            (os.environ.get("ProgramFiles(x86)"), os.environ.get("ProgramFiles"), os.environ.get("LOCALAPPDATA")),
        ):
            for relative in (
                r"Microsoft\Edge\Application\msedge.exe",
                r"Google\Chrome\Application\chrome.exe",
                r"BraveSoftware\Brave-Browser\Application\brave.exe",
            ):
                if os.path.exists(os.path.join(root, relative)):
                    return os.path.join(root, relative)
    return None


def main(argv=None) -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--exe", default=None, help="path to the prebuilt or built venide executable")
    parser.add_argument(
        "--data",
        default=None,
        help="the data folder (pc_settings.ini, shared saves); default: Venide's own",
    )
    parser.add_argument(
        "--release",
        action="store_true",
        help="run in release mode (prebuilt binaries: dump setup, settings and launch only)",
    )
    parser.add_argument("--port", type=int, default=0, help="the port to listen on (0: any free one)")
    parser.add_argument("--no-window", action="store_true", help="don't open a browser window")
    args = parser.parse_args(argv)

    if getattr(sys, "frozen", False):
        # PyInstaller points this at its own libraries: the browser, RPCS3 and the game need the system's.
        original = os.environ.pop("LD_LIBRARY_PATH_ORIG", None)
        os.environ.pop("LD_LIBRARY_PATH", None)
        if original is not None:
            os.environ["LD_LIBRARY_PATH"] = original

    launcher = Launcher(exe=args.exe, data=args.data, release=True if args.release else None)
    server = make_server(launcher, args.port)
    url = "http://127.0.0.1:%d/" % server.server_address[1]
    print("Affogato Launcher: %s" % url, flush=True)
    threading.Thread(target=server.serve_forever, daemon=True).start()
    browser = None if args.no_window else find_browser()

    def leave(signum, frame):
        raise SystemExit(128 + signum)

    for name in ("SIGTERM", "SIGHUP", "SIGBREAK"):
        if hasattr(signal, name):
            signal.signal(getattr(signal, name), leave)
    try:
        if browser:
            subprocess.run(
                [
                    browser,
                    "--app=" + url,
                    "--window-size=1280,720",
                    "--no-first-run",
                    "--no-default-browser-check",
                    "--user-data-dir=" + os.path.join(launcher.work, "profile"),
                ]
            )
        else:
            if not args.no_window:
                webbrowser.open(url)
            while not server.exit.wait(0.5):
                pass
    except KeyboardInterrupt:
        pass
    finally:
        with launcher.lock:
            if launcher.building:
                launcher.stop_build()
        server.shutdown()
        if launcher.release and launcher.game_proc:
            # An AppImage is unmounted when its first process ends, under a game still running from it.
            launcher.game_proc.wait()
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
