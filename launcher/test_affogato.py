"""Self-checks for the Venide Affogato Launcher backend (no network, no real build).

    python3 -m unittest discover -s launcher
    python3 launcher/test_affogato.py
"""

from __future__ import annotations

import hashlib
import http.client
import json
import os
import shutil
import struct
import sys
import tempfile
import textwrap
import threading
import time
import unittest
from unittest import mock

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

import affogato  # noqa: E402

ACV = affogato.game_by_id("acv")
ACVD = affogato.game_by_id("acvd")


def make_param_sfo(entries: dict[str, str | int]) -> bytes:
    """Build a minimal valid PS3 PARAM.SFO binary for testing."""
    key_table = bytearray()
    data_table = bytearray()
    index_entries = []
    for key, val in entries.items():
        key_off = len(key_table)
        key_table.extend(key.encode("utf-8") + b"\x00")
        data_off = len(data_table)
        if isinstance(val, int):
            raw = struct.pack("<I", val)
            fmt = 0x0404
            data_len = data_max = 4
        else:
            raw = val.encode("utf-8") + b"\x00"
            fmt = 0x0204
            data_len = len(raw)
            data_max = (data_len + 3) & ~3
            raw = raw.ljust(data_max, b"\x00")
        data_table.extend(raw)
        index_entries.append((key_off, fmt, data_len, data_max, data_off))

    # Align key table to 4 bytes
    while len(key_table) % 4:
        key_table.append(0)

    key_table_off = 20 + len(index_entries) * 16
    data_table_off = key_table_off + len(key_table)
    header = struct.pack("<4sIIII", b"\x00PSF", 0x00000101, key_table_off, data_table_off, len(index_entries))
    index_blob = b"".join(struct.pack("<HHIII", *e) for e in index_entries)
    return header + index_blob + bytes(key_table) + bytes(data_table)


def make_fake_self(tag: bytes = b"acv") -> bytes:
    return b"SCE\x00" + tag.ljust(60, b"\x00")


def make_fake_ppc64_elf(tag: bytes = b"acv") -> bytes:
    # e_ident: 7f ELF, ELFCLASS64 (2), ELFDATA2MSB (2), EV_CURRENT (1)
    e_ident = b"\x7fELF\x02\x02\x01" + b"\x00" * 9
    # big-endian e_type=ET_EXEC(2), e_machine=EM_PPC64(0x15)
    return e_ident + struct.pack(">HH", 2, 0x15) + tag.ljust(44, b"\x00")


def make_launcher(root: str, **kw) -> affogato.Launcher:
    """Create a launcher backed by a temporary source checkout."""
    os.makedirs(os.path.join(root, "scripts"), exist_ok=True)
    open(os.path.join(root, "scripts", "build_venide.py"), "w").close()
    os.makedirs(os.path.join(root, "assets"), exist_ok=True)
    with open(os.path.join(root, "assets", "icon.svg"), "w") as h:
        h.write("<svg/>")
    with open(os.path.join(root, "assets", "venide-patch.png"), "wb") as h:
        h.write(b"\x89PNG\r\n\x1a\n")
    launcher = affogato.Launcher(
        repo=root,
        exe=os.path.join(root, "bin", affogato.EXE_NAME),
        data=os.path.join(root, "data"),
        **kw,
    )
    launcher.ui = os.path.join(root, "ui")
    os.makedirs(os.path.join(launcher.ui, "fonts"), exist_ok=True)
    with open(os.path.join(launcher.ui, "index.html"), "w") as h:
        h.write('<meta name="affogato-token" content="{{TOKEN}}">')
    for f in affogato.FONTS:
        with open(os.path.join(launcher.ui, "fonts", f), "wb") as h:
            h.write(b"wOF2")
    return launcher


def stub_exe(path: str, built_games=("acv", "acvd"), record: str = None) -> None:
    """Stand-in for `venide`: answers --list-games and records argv when launched."""
    os.makedirs(os.path.dirname(path), exist_ok=True)
    lines = "".join(
        "%s\\t%s\\t%s\\t%d\\n" % (g["id"], g["title_id"], g["title"], 1 if g["id"] in built_games else 0)
        for g in affogato.GAMES
    )
    with open(path, "w") as h:
        h.write(
            textwrap.dedent(
                """\
                #!%s
                import json, os, sys, time
                if sys.argv[1:] == ["--list-games"]:
                    sys.stdout.write("%s")
                    sys.exit(0)
                json.dump({"argv": sys.argv[1:], "cwd": os.getcwd()}, open(%r, "w"))
                print("started")
                time.sleep(0.5)
                sys.exit(int(os.environ.get("STUB_EXIT", "0")))
                """
                % (sys.executable, lines, record or os.devnull)
            )
        )
    os.chmod(path, 0o755)


class Ini(unittest.TestCase):
    def test_parse_handles_bom_comments_and_whitespace(self):
        data = (
            "\ufeffresolution = 1080p \r\n# comment=1\n\nno equals\n"
            "  fullscreen\t=on\r\n=empty key\n"
        ).encode("utf-8")
        self.assertEqual(affogato.parse_ini(data), {"resolution": "1080p", "fullscreen": "on"})

    def test_format_sorted_with_header_and_crlf_on_windows(self):
        text = affogato.format_ini({"fullscreen": "on", "audio": "off"}, platform="linux").decode()
        self.assertEqual(text, affogato.HEADER + "audio=off\nfullscreen=on\n")
        win = affogato.format_ini({"fullscreen": "on", "audio": "off"}, platform="windows")
        self.assertEqual(win, affogato.HEADER.replace("\n", "\r\n").encode() + b"audio=off\r\nfullscreen=on\r\n")
        self.assertEqual(affogato.parse_ini(win), {"audio": "off", "fullscreen": "on"})

    def test_round_trip_keeps_unknown_keys(self):
        with tempfile.TemporaryDirectory() as root:
            launcher = make_launcher(root)
            os.makedirs(os.path.dirname(launcher.settings_path), exist_ok=True)
            with open(launcher.settings_path, "wb") as h:
                h.write(b"\xef\xbb\xbflast_game=acvd\ngame_acv=/games/acv\n")
            launcher.set_setting({"key": "fullscreen", "value": "on"})
            vals = affogato.read_settings(launcher.settings_path)
            self.assertEqual(vals, {"fullscreen": "on", "game_acv": "/games/acv", "last_game": "acvd"})
            launcher.set_setting({"key": "fullscreen", "value": None})
            self.assertNotIn("fullscreen", affogato.read_settings(launcher.settings_path))


class Validation(unittest.TestCase):
    with open(os.path.join(affogato.HERE, "settings.json"), encoding="utf-8") as _h:
        catalog = json.load(_h)

    def bad(self, key, value, platform="linux"):
        with self.assertRaises(affogato.ApiError) as caught:
            affogato.validate(self.catalog, key, value, platform=platform)
        self.assertEqual(caught.exception.status, 400)

    def test_rules(self):
        ok = lambda k, v, p="linux": affogato.validate(self.catalog, k, v, platform=p)
        for res in ("720p", "1080p", "1440p", "2160p"):
            ok("resolution", res)
        for scale in ("720p", "1080p", "1440p", "2160p", "2880p"):
            ok("resolution_scale", scale)
        self.bad("resolution_scale", "480p")
        self.bad("resolution_scale", "200")
        ok("fullscreen", "on")
        ok("audio_buffer_ms", "40")
        ok("button_prompts", "playstation")
        ok("mouse_look", "on")
        ok("mouse_capture", "click")
        ok("mouse_capture", "always")
        ok("mouse_sensitivity", "125")
        ok("mouse_invert_y", "on")
        ok("mouse_invert_x", "off")
        ok("bind_move_up", "W")
        ok("bind_r2", "MOUSE_LEFT")
        ok("bind_l2", "MOUSE_RIGHT")
        ok("bind_r3", "WHEEL_UP")
        ok("bind_cam_up", "NONE")
        ok("resolution", None)
        self.bad("resolution", "480p")
        self.bad("resolution", 720)
        self.bad("audio_buffer_ms", "15")
        self.bad("audio_buffer_ms", "130")
        self.bad("audio_buffer_ms", "\u0664\u0660")
        self.bad("mouse_capture", "bogus")
        self.bad("mouse_sensitivity", "103")
        self.bad("mouse_sensitivity", "250")
        self.bad("bind_move_up", "NOT_A_KEY")
        self.bad("nonsense", "1")
        self.bad(None, "1")
        self.bad("fullscreen", "on\noff")
        # Linux-only settings are rejected on Windows
        ok("guest_shaders", "on", p="linux")
        self.bad("guest_shaders", "on", platform="windows")

    def test_catalog_integrity_and_recomplauncher_alignment(self):
        titles = [t["title"] for t in self.catalog["tabs"]]
        self.assertEqual(titles, ["DISPLAY", "GRAPHICS", "AUDIO", "CONTROLS", "SYSTEM"])
        rows = affogato.catalog_rows(self.catalog, platform="linux")
        valid_keys = set(self.catalog.get("key_names", {}).values())
        for row in rows.values():
            if row["kind"] == "choice":
                self.assertIn(row["default"], row["values"], row["key"])
                self.assertEqual(len(row["values"]), len(row["labels"]), row["key"])
            if row["kind"] == "key":
                self.assertTrue(
                    row["default"] == "NONE" or row["default"] in valid_keys,
                    (row["key"], row["default"]),
                )
            self.assertNotRegex(json.dumps(row), r"Deimos|Phobos|Layered|PS2|SLUS")

        with open(os.path.join(affogato.REPO, "recomplauncher.json"), encoding="utf-8") as h:
            manifest = json.load(h)
        self.assertEqual([i["id"] for i in manifest["inputs"]], ["acv", "acvd"])
        for setting in manifest["settings"]:
            self.assertIn(setting["id"], rows)

    def test_defaults_resets_only_selected_tab(self):
        with tempfile.TemporaryDirectory() as root:
            launcher = make_launcher(root)
            launcher.set_setting({"key": "fullscreen", "value": "on"})
            launcher.set_setting({"key": "audio_mute", "value": "on"})
            vals = launcher.defaults({"tab": "display"})["settings"]["values"]
            self.assertEqual(vals, {"audio_mute": "on"})
            with self.assertRaises(affogato.ApiError):
                launcher.defaults({"tab": "unknown"})

    def test_default_data_dir(self):
        with mock.patch.dict(os.environ, {"XDG_DATA_HOME": "/xdg", "RECOMPLAUNCHER_DATA": ""}), \
                mock.patch.object(affogato, "PLATFORM", "linux"):
            self.assertEqual(affogato.default_data_dir("/opt/venide/venide"), "/xdg/venide")
        with mock.patch.dict(os.environ, {"RECOMPLAUNCHER_DATA": "/rl"}):
            self.assertEqual(affogato.default_data_dir("/opt/venide/venide"), "/rl")


class Ps3Verification(unittest.TestCase):
    def test_parse_param_sfo_valid_and_invalid(self):
        with tempfile.TemporaryDirectory() as root:
            sfo = os.path.join(root, "PARAM.SFO")
            with open(sfo, "wb") as h:
                h.write(make_param_sfo({"TITLE_ID": "BLUS30516", "APP_VER": "01.03", "PARENTAL_LEVEL": 5}))
            parsed = affogato.parse_param_sfo(sfo)
            self.assertEqual(parsed["TITLE_ID"], "BLUS30516")
            self.assertEqual(parsed["APP_VER"], "01.03")
            self.assertEqual(parsed["PARENTAL_LEVEL"], 5)

            bad = os.path.join(root, "BAD.SFO")
            with open(bad, "wb") as h:
                h.write(b"NOT_SFO_DATA")
            with self.assertRaises(ValueError):
                affogato.parse_param_sfo(bad)

    def test_check_game_missing_not_found_and_unreadable(self):
        self.assertEqual(affogato.check_game(None, ACV)["status"], "missing")
        self.assertEqual(affogato.check_game("/no/such/path", ACVD)["status"], "not_found")
        with tempfile.TemporaryDirectory() as root:
            junk = os.path.join(root, "EBOOT.BIN")
            with open(junk, "wb") as h:
                h.write(b"random garbage bytes")
            self.assertEqual(affogato.check_game(junk, ACV)["status"], "unreadable")
            # Little-endian x86-64 ELF must be rejected as non-PPC64
            x64_elf = os.path.join(root, "x64.elf")
            with open(x64_elf, "wb") as h:
                h.write(b"\x7fELF\x02\x01\x01" + b"\x00" * 9 + struct.pack("<HH", 2, 0x3E) + b"\x00" * 32)
            self.assertEqual(affogato.check_game(x64_elf, ACV)["status"], "unreadable")

    def test_check_game_disc_folder_update_folder_elf_and_wrong_game(self):
        with tempfile.TemporaryDirectory() as root:
            acv_self = make_fake_self(b"acv-103")
            acv_elf = make_fake_ppc64_elf(b"acv-103")
            acvd_self = make_fake_self(b"acvd-102")
            acv_builds = {
                "update_103": {
                    "app_ver": "01.03",
                    "self_sha256": hashlib.sha256(acv_self).hexdigest(),
                    "elf_sha256": hashlib.sha256(acv_elf).hexdigest(),
                }
            }
            acvd_builds = {
                "update_102": {
                    "app_ver": "01.02",
                    "self_sha256": hashlib.sha256(acvd_self).hexdigest(),
                }
            }
            games = [dict(ACV, builds=acv_builds), dict(ACVD, builds=acvd_builds)]

            # 1. Full PS3 disc layout: <dir>/PS3_GAME/PARAM.SFO + USRDIR/EBOOT.BIN
            disc_dir = os.path.join(root, "Armored Core V [BLUS30516]")
            os.makedirs(os.path.join(disc_dir, "PS3_GAME", "USRDIR"))
            with open(os.path.join(disc_dir, "PS3_GAME", "PARAM.SFO"), "wb") as h:
                h.write(make_param_sfo({"TITLE_ID": "BLUS30516", "APP_VER": "01.03", "TITLE": "Armored Core V"}))
            with open(os.path.join(disc_dir, "PS3_GAME", "USRDIR", "EBOOT.BIN"), "wb") as h:
                h.write(acv_self)

            got = affogato.check_game(disc_dir, games[0], builds_override=acv_builds, all_games=games)
            self.assertEqual(got["status"], "verified")
            self.assertEqual((got["title_id"], got["region"], got["kind"], got["variant"]),
                             ("BLUS30516", "NTSC-U", "SELF", "update_103"))
            self.assertEqual(got["vfs_root"], disc_dir)

            # Passing ACV disc to ACVD -> wrong_game naming Armored Core V
            wrong = affogato.check_game(disc_dir, games[1], builds_override=acvd_builds, all_games=games)
            self.assertEqual(wrong["status"], "wrong_game")
            self.assertIn("Armored Core V", wrong["message"])

            # 2. Update folder under dev_hdd0/game/BLUS30516
            hdd0 = os.path.join(root, "dev_hdd0")
            upd_dir = os.path.join(hdd0, "game", "BLUS30516")
            os.makedirs(os.path.join(upd_dir, "USRDIR"))
            with open(os.path.join(upd_dir, "PARAM.SFO"), "wb") as h:
                h.write(make_param_sfo({"TITLE_ID": "BLUS30516", "APP_VER": "01.03"}))
            with open(os.path.join(upd_dir, "USRDIR", "EBOOT.BIN"), "wb") as h:
                h.write(acv_self)

            got_upd = affogato.check_game(upd_dir, games[0], builds_override=acv_builds, all_games=games)
            self.assertEqual(got_upd["status"], "verified")
            self.assertEqual(got_upd["update_root"], upd_dir)
            self.assertEqual(got_upd["hdd0_root"], hdd0)

            # 3. Bare decrypted EBOOT.elf
            elf_path = os.path.join(root, "EBOOT.elf")
            with open(elf_path, "wb") as h:
                h.write(acv_elf)
            got_elf = affogato.check_game(elf_path, games[0], builds_override=acv_builds, all_games=games)
            self.assertEqual((got_elf["status"], got_elf["kind"], got_elf["variant"]), ("verified", "ELF", "update_103"))

            # 4. Bare ACVD SELF given to ACV without PARAM.SFO -> wrong_game
            acvd_bin = os.path.join(root, "ACVD_EBOOT.BIN")
            with open(acvd_bin, "wb") as h:
                h.write(acvd_self)
            wrong_bin = affogato.check_game(acvd_bin, games[0], builds_override=acv_builds, all_games=games)
            self.assertEqual(wrong_bin["status"], "wrong_game")
            self.assertIn("Verdict Day", wrong_bin["message"])

            # 5. Unknown SELF hash -> bad_hash
            bad_bin = os.path.join(root, "BAD_EBOOT.BIN")
            with open(bad_bin, "wb") as h:
                h.write(make_fake_self(b"unknown-build"))
            bad = affogato.check_game(bad_bin, games[0], builds_override=acv_builds, all_games=games)
            self.assertEqual(bad["status"], "bad_hash")


class ServerAndPipeline(unittest.TestCase):
    def setUp(self):
        self.root = tempfile.mkdtemp()
        self.launcher = make_launcher(self.root)
        self.server = affogato.make_server(self.launcher, 0)
        self.port = self.server.server_address[1]
        threading.Thread(target=self.server.serve_forever, daemon=True).start()

    def tearDown(self):
        self.server.shutdown()
        self.server.server_close()
        if self.launcher.game_proc and self.launcher.game_proc.poll() is None:
            self.launcher.game_proc.kill()
            self.launcher.game_proc.wait()
        shutil.rmtree(self.root)

    def request(self, method, path, body=None, token=True, host=None):
        conn = http.client.HTTPConnection("127.0.0.1", self.port, timeout=10)
        conn.putrequest(method, path, skip_host=True)
        conn.putheader("Host", host or "127.0.0.1:%d" % self.port)
        if token:
            conn.putheader("X-Affogato-Token", self.server.token if token is True else token)
        data = json.dumps(body).encode() if body is not None else b""
        if method == "POST":
            conn.putheader("Content-Type", "application/json")
            conn.putheader("Content-Length", str(len(data)))
        conn.endheaders(data)
        response = conn.getresponse()
        payload = response.read()
        conn.close()
        return response.status, payload

    def test_security_and_static_assets(self):
        self.assertEqual(self.request("GET", "/api/state", token=False)[0], 403)
        self.assertEqual(self.request("GET", "/api/state", token="bad")[0], 403)
        self.assertEqual(self.request("GET", "/api/state", host="evil.example:%d" % self.port)[0], 403)
        self.assertEqual(self.request("GET", "/", host="evil.example")[0], 403)

        status, html = self.request("GET", "/", token=False)
        self.assertEqual(status, 200)
        self.assertIn(self.server.token.encode(), html)
        self.assertEqual(self.request("GET", "/patch.png", token=False)[0], 200)
        self.assertEqual(self.request("GET", "/icon", token=False)[0], 200)
        self.assertEqual(self.request("GET", "/fonts/orbitron-700.woff2", token=False)[0], 200)

        status, payload = self.request("GET", "/api/state", host="localhost:%d" % self.port)
        self.assertEqual(status, 200)
        state = json.loads(payload)
        self.assertEqual(state["mode"], "dev")
        self.assertEqual([g["id"] for g in state["games"]], ["acv", "acvd"])
        self.assertEqual([s["id"] for s in state["build"]["steps"]],
                         ["verify", "decrypt", "analyze", "lift", "compile"])

    def test_release_mode_disables_build(self):
        with tempfile.TemporaryDirectory() as root:
            rel = affogato.Launcher(repo=root, data=os.path.join(root, "data"))
            self.assertTrue(rel.release)
            self.assertEqual(rel.state()["mode"], "release")
            with self.assertRaises(affogato.ApiError) as caught:
                rel.start_build({"from": "start"})
            self.assertEqual(caught.exception.status, 409)

    def test_release_finds_rpcs3_and_decrypts_on_first_play(self):
        with tempfile.TemporaryDirectory() as root:
            home, elf = os.path.join(root, "home"), make_fake_ppc64_elf(b"v103")
            config = os.path.join(home, ".config", "rpcs3")
            disc = os.path.join(root, "disc: ACV")   # a colon, as in a games.yml value
            usrdir = os.path.join(root, "hdd", "game", "BLUS30516", "USRDIR")
            for folder in (config, os.path.join(disc, "PS3_GAME", "USRDIR"), usrdir):
                os.makedirs(folder)

            def write(path, data):
                with open(path, "wb") as h:
                    h.write(data)

            write(os.path.join(config, "vfs.yml"),
                  b'$(EmulatorDir): ""\n/dev_hdd0/: %s/hdd/\n/dev_flash/: $(EmulatorDir)dev_flash/\n' % root.encode())
            write(os.path.join(disc, "PS3_GAME", "USRDIR", "EBOOT.BIN"), make_fake_self(b"v100"))
            write(os.path.join(disc, "PS3_GAME", "PARAM.SFO"), make_param_sfo({"TITLE_ID": "BLUS30516", "APP_VER": "01.00"}))

            app, bin_dir = os.path.join(root, "app"), os.path.join(root, "bin")
            os.makedirs(bin_dir)
            recorded = os.path.join(root, "launch.json")
            stub_exe(os.path.join(app, affogato.EXE_NAME), built_games=("acv",), record=recorded)
            rel = affogato.Launcher(repo=app, data=os.path.join(root, "data"), release=True)
            digest = lambda data: hashlib.sha256(data).hexdigest()
            rel._game_entry("acv")["builds"] = {
                "disc_100": {"app_ver": "01.00", "self_sha256": digest(make_fake_self(b"v100"))},
                "update_103": {"app_ver": "01.03", "self_sha256": digest(make_fake_self(b"v103")), "elf_sha256": digest(elf)},
            }
            with mock.patch.dict(os.environ, {"HOME": home, "PATH": bin_dir}):
                # The disc's own 01.00 executable isn't the one a release runs.
                self.assertEqual(rel.set_game({"game": "acv", "path": disc})["dump"]["status"], "needs_update")
                write(os.path.join(usrdir, "EBOOT.BIN"), make_fake_self(b"v103"))
                self.assertEqual(rel.set_game({"game": "acv", "path": usrdir})["dump"]["status"], "needs_disc")
                write(os.path.join(config, "games.yml"), b"BLUS30516: %s/\n" % disc.encode())
                for path in (disc, usrdir):
                    dump = rel.set_game({"game": "acv", "path": path})["dump"]
                    self.assertEqual((dump["status"], dump["vfs_root"], dump["hdd0_root"]),
                                     ("verified", disc, os.path.join(root, "hdd")))

                with self.assertRaises(affogato.ApiError) as caught:
                    rel.play({"game": "acv"})
                self.assertIn("RPCS3 is needed", caught.exception.message)

                def rpcs3(output):
                    path = os.path.join(bin_dir, "rpcs3")
                    write(path, b"#!%s\nimport sys\nopen(sys.argv[2][:-3] + 'elf', 'wb').write(%r)\n"
                          % (sys.executable.encode(), output))
                    os.chmod(path, 0o755)

                rpcs3(b"not the game")
                with self.assertRaises(affogato.ApiError):
                    rel.play({"game": "acv"})
                self.assertFalse(os.path.exists(rel._extracted_elf("acv")))
                rpcs3(elf)
                rel.play({"game": "acv"})
                rel.game_proc.wait(timeout=5)
            self.assertEqual(os.listdir(os.path.dirname(rel._extracted_elf("acv"))), ["EBOOT.elf"])
            with open(recorded, encoding="utf-8") as h:
                launch = json.load(h)
            self.assertEqual(launch["argv"][launch["argv"].index("--eboot") + 1], rel._extracted_elf("acv"))
            self.assertEqual(launch["argv"][launch["argv"].index("--vfs") + 1], disc)
            self.assertEqual(launch["cwd"], rel.folder)

    def test_windows_finds_rpcs3_where_it_was_unpacked(self):
        with tempfile.TemporaryDirectory() as root:
            rpcs3, disc = os.path.join(root, "Downloads", "rpcs3-v0.0.40"), os.path.join(root, "disc")
            eboot = os.path.join(rpcs3, "dev_hdd0", "game", "BLUS30516", "USRDIR", "EBOOT.BIN")
            for folder in (os.path.join(rpcs3, "config"), os.path.join(rpcs3, "dev_flash", "sys"),
                           os.path.dirname(eboot), os.path.join(disc, "PS3_GAME")):
                os.makedirs(folder)
            for path, text in ((eboot, ""), (os.path.join(rpcs3, "rpcs3.exe"), ""),
                               (os.path.join(rpcs3, "config", "games.yml"), "BLUS30516: %s/\n" % disc)):
                with open(path, "w", encoding="utf-8") as h:
                    h.write(text)
            with mock.patch.object(affogato, "PLATFORM", "windows"), \
                    mock.patch.dict(os.environ, {"USERPROFILE": root, "PATH": ""}):
                self.assertEqual(affogato.rpcs3_paths("BLUS30516"), {
                    "disc": disc, "update_eboot": eboot, "hdd0": os.path.join(rpcs3, "dev_hdd0"),
                    "dev_flash": os.path.join(rpcs3, "dev_flash")})
                self.assertEqual(affogato.rpcs3_command(root), [os.path.join(rpcs3, "rpcs3.exe")])

    def test_commands_drive_build_venide(self):
        dumps = {
            "acv": {"status": "verified", "eboot": "/acv/EBOOT.BIN", "variant": "update_103"},
            "acvd": {"status": "verified", "eboot": "/acvd/EBOOT.BIN", "variant": "update_102"},
        }
        cmds = self.launcher.commands(dumps)
        script = os.path.join(self.root, "scripts", "build_venide.py")
        self.assertEqual(
            cmds["decrypt"][0],
            [sys.executable, script, "decrypt", "--game", "acv", "--variant", "update_103", "--eboot", "/acv/EBOOT.BIN"],
        )
        self.assertEqual(
            cmds["lift"][1],
            [sys.executable, script, "lift", "--game", "acvd", "--variant", "update_102", "--spu"],
        )
        self.assertEqual(cmds["compile"][0][:5], [sys.executable, script, "build", "--game", "both"])

        # Disabling SPU lift removes --spu
        self.launcher.set_setting({"key": "build_spu", "value": "off"})
        cmds2 = self.launcher.commands(dumps)
        self.assertNotIn("--spu", cmds2["lift"][0])

    def test_stub_build_and_play_flow(self):
        # Set up a verified ELF dump for ACV
        elf_bytes = make_fake_ppc64_elf(b"acv-run")
        elf_path = os.path.join(self.root, "EBOOT.elf")
        with open(elf_path, "wb") as h:
            h.write(elf_bytes)
        acv_entry = self.launcher._game_entry("acv")
        acv_entry["builds"] = {"update_103": {"app_ver": "01.03", "elf_sha256": hashlib.sha256(elf_bytes).hexdigest()}}

        res = self.launcher.set_game({"game": "acv", "path": elf_path})
        self.assertEqual(res["dump"]["status"], "verified")

        # Write a stub build_venide.py that succeeds immediately
        with open(self.launcher.build_script, "w") as h:
            h.write("import sys; print('stub', sys.argv[1:])\n")
        self.launcher.start_build({"from": "start"})
        deadline = time.time() + 10
        while self.launcher.building and time.time() < deadline:
            time.sleep(0.05)
        st = self.launcher.state()
        self.assertFalse(st["build"]["running"])
        self.assertEqual(st["build"]["percent"], 100)
        self.assertTrue(all(s["status"] == "done" for s in st["build"]["steps"]))

        # Install stub `venide` binary reporting acv built
        recorded = os.path.join(self.root, "launch.json")
        stub_exe(self.launcher.exe, built_games=("acv",), record=recorded)
        st2 = self.launcher.state()
        acv_state = next(g for g in st2["games"] if g["id"] == "acv")
        self.assertTrue(acv_state["built"])
        self.assertTrue(acv_state["ready"])

        play_res = self.launcher.play({"game": "acv"})
        self.assertTrue(play_res["ok"])
        # Settings are locked while running
        with self.assertRaises(affogato.ApiError) as caught:
            self.launcher.set_setting({"key": "fullscreen", "value": "on"})
        self.assertEqual(caught.exception.status, 409)

        self.launcher.game_proc.wait(timeout=5)
        self.launcher.state()
        self.assertFalse(self.launcher.game_running)
        with open(recorded, encoding="utf-8") as h:
            launch = json.load(h)
        self.assertIn("--title", launch["argv"])
        self.assertIn("acv", launch["argv"])
        self.assertIn("--eboot", launch["argv"])
        self.assertEqual(affogato.read_settings(self.launcher.settings_path).get("last_game"), "acv")


if __name__ == "__main__":
    unittest.main()
