Venide - Armored Core V, PC port, version {version}
===================================================

An unofficial, fan-made native PC port of Armored Core V (PS3, NTSC-U,
BLUS30516). The game's PS3 program was statically recompiled to C++ and
compiled for modern PCs; it runs natively on your machine, not in an emulator.

This download contains NO game assets or disc data, and no PS3 firmware. You
need your own copy of the game.

Not affiliated with, endorsed by or sponsored by FromSoftware, Bandai Namco or
Sony Interactive Entertainment. Armored Core is a trademark of FromSoftware,
Inc. and all other trademarks belong to their owners.

This is an EARLY build: expect bugs and incomplete features. Armored Core:
Verdict Day is not in this release yet.


What you need
-------------

* Linux (x86-64, glibc 2.35 or later: Ubuntu 22.04, Debian 12, SteamOS,
  Fedora 36 and later)
* A processor with AVX2 and a GPU with Vulkan 1.1 or later. A faster AVX-512
  program is included and started automatically on processors that have it
* RPCS3 (rpcs3.net) with the PS3 firmware installed. Venide uses it once, to
  decrypt the game's EBOOT.BIN, and reads the firmware's MP3 decoder from it
* Your own dump of Armored Core V (USA, BLUS30516) as a folder, not an .iso,
  added to RPCS3
* The game's update 01.03, installed in RPCS3


Getting started
---------------

1. Mark the AppImage executable and start it:
     chmod +x Venide-PC-*.AppImage && ./Venide-PC-*.AppImage
2. The Affogato Launcher opens in your browser. It finds the game where RPCS3
   has it. If it doesn't, open Assembly and choose the folder holding PS3_GAME.
3. Choose Armored Core V. The first start decrypts the game's program, which
   takes a few seconds.

Without RPCS3 you can start the game yourself, from an EBOOT.elf you already
decrypted from update 01.03:
     ./Venide-PC-*.AppImage --title acv --vfs <disc folder> \
         --hdd0 <dev_hdd0 folder> --eboot <EBOOT.elf>


Where your files go
-------------------

~/.local/share/venide (or $XDG_DATA_HOME/venide):

  pc_settings.ini   Your settings and the path to your dump
  saves/            Your saves
  games/            The decrypted program, made from your own copy
  venide.log        The last run's log (attach it when reporting a bug)


Source and bug reports
----------------------

https://github.com/Zexyen/venide


Licences
--------

Venide's own code is under the MIT licence (it does not cover the game).
Third-party licences are in THIRD-PARTY-NOTICES.txt.
