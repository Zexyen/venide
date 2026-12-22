"""python3 -m unittest scripts/test_release.py"""
import os
import shutil
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import release  # noqa: E402


class CheckProgram(unittest.TestCase):
    def test_refuses_game_bytes_build_folders_and_installed_libraries(self):
        game = os.urandom(65536)
        with tempfile.TemporaryDirectory() as tmp:
            exe = Path(tmp) / "exe"
            for extra, why in ((b"", None), (game[16384:16448], "bytes of EBOOT.elf"), (b"/home/someone/x.c\0", "build folder")):
                shutil.copyfile("/bin/true", exe)
                with open(exe, "ab") as handle:
                    handle.write(extra)
                if why:
                    with self.assertRaisesRegex(SystemExit, why):
                        release.check_program(exe, game)
                else:
                    release.check_program(exe, game)
            allowed, release.SYSTEM_LIBS = release.SYSTEM_LIBS, set()
            try:
                with self.assertRaisesRegex(SystemExit, "installed"):
                    release.check_program(exe, game)
            finally:
                release.SYSTEM_LIBS = allowed


if __name__ == "__main__":
    unittest.main()
