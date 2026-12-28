Venide {version}: Armored Core V and Verdict Day on PC
======================================================

An unofficial native PC version of Armored Core V and Armored Core: Verdict Day,
recompiled from the Xbox 360 versions. It is not affiliated with or endorsed by
FromSoftware, Bandai Namco or Microsoft.

There are no game files in this download. You need your own copy of each game
that you want to play. One of them is enough.
This is an early build, so expect bugs.


What you need
-------------

* An .iso of your own Xbox 360 disc, and the title update for it. Updates for
  other discs do not fit:
    Armored Core V, USA version: Title Update 3 (version 1.03), title ID
    4E4D084F, media ID 320FF4C0
    Verdict Day, World version (En, Fr, De, Es, It): Title Update 1 (version
    1.01), title ID 4E4D0864, media ID 1307F51A
* Windows 10 or 11 (64-bit) with a Direct3D 12 GPU and the Microsoft Visual C++
  Redistributable: https://aka.ms/vs/17/release/vc_redist.x64.exe
  or 64-bit Linux with a Vulkan GPU and glibc 2.35 or later (Ubuntu 22.04,
  Debian 12, SteamOS, Fedora 36 or later)
* About 4 GB of free space for Armored Core V, and 6 GB for Verdict Day


Setup
-----

The update is the file itself, not a zip of it.

Windows: extract the whole .zip to a folder of your own, not Program Files. Open
a Command Prompt in that folder and run these with the paths of your files.

Armored Core V:

  rexglue.exe vfs dump "C:\path\to\acv.iso" assets
  rexglue.exe vfs dump "C:\path\to\title-update" update
  copy update\default.xexp assets

Verdict Day, which has its files in the acvd folder:

  rexglue.exe vfs dump "C:\path\to\acvd.iso" acvd\assets
  rexglue.exe vfs dump "C:\path\to\title-update" acvd\update
  copy acvd\update\default.xexp acvd\assets

Linux: open a terminal in the folder of the AppImage and run these with the paths
of your files. Run the second one once for each game:

  chmod +x Venide-PC-*.AppImage
  ./Venide-PC-*.AppImage --setup /path/to/disc.iso /path/to/title-update

After this you only need to start acv.exe or the AppImage. It opens the Affogato
Launcher, which shows if the game files and the update were found. Windows may
warn that the program is not signed: choose More info, then Run anyway.


Playing
-------

The launcher opens with Armored Core V. Choose Armored Core: Verdict Day there to
change to it. Each game has its own settings. On Windows, acvd.exe opens the
launcher with Verdict Day.

To start a game without the launcher, for example from a shortcut or Steam:

  Windows: acv.exe --acv                  or  acv.exe --acvd
  Linux:   ./Venide-PC-*.AppImage --acv   or  ./Venide-PC-*.AppImage --acvd

F9 opens the settings in the game. A controller, or keyboard and mouse, work at
once. The keys are listed at https://github.com/Zexyen/venide#keyboard-and-mouse

Saves and settings are in the save folder, and those of Verdict Day in acvd/save:

  Windows: next to acv.exe. To move to a newer version, copy save, assets, update
           and acvd to its folder
  Linux:   ~/.local/share/venide, or $XDG_DATA_HOME/venide. A newer AppImage finds
           them by itself. From the .tar.gz of v0.3.0, move save, assets and update
           there

Saves of v0.1.0 and v0.2-beta1 are from
the PS3 version and do not work here.


Bugs and source code
--------------------

https://github.com/Zexyen/venide

Attach the newest log when you report a bug. On Windows they are in the logs folder
next to acv.exe, on Linux in ~/.config/acv/logs or ~/.config/acvd/logs.


Licences
--------

Venide is under the MIT licence, in LICENSE.txt. It does not cover the games. The
licences of the libraries are in the licenses folder. The rexglue program is
under the GNU GPL, see rexglue-NOTICE.txt.
