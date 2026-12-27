Venide {version}: Armored Core V on PC
======================================

An unofficial native PC version of Armored Core V, recompiled from the Xbox 360
version. It is not affiliated with or endorsed by FromSoftware, Bandai Namco or
Microsoft.

There are no game files in this download. You need your own copy of the game.
This is an early build, so expect bugs.


What you need
-------------

* An .iso of your own Xbox 360 disc of Armored Core V, USA version
* Title Update 3 (version 1.03) for that disc: title ID 4E4D084F, media ID
  320FF4C0. Updates for other discs do not fit
* Windows 10 or 11 (64-bit) with a Direct3D 12 GPU and the Microsoft Visual C++
  Redistributable: https://aka.ms/vs/17/release/vc_redist.x64.exe
  or 64-bit Linux with a Vulkan GPU, glibc 2.38 and libstdc++ 13 or later
  (Ubuntu 24.04, Debian 13, Fedora 39 or later)
* About 4 GB of free space


Setup
-----

Extract the whole download to a folder of your own, not Program Files. Open a
terminal in that folder and run these commands with the paths of your files. The
update is the file itself, not a zip of it.

Windows (Command Prompt):

  rexglue.exe vfs dump "C:\path\to\acv.iso" assets
  rexglue.exe vfs dump "C:\path\to\title-update" update
  copy update\default.xexp assets
  acv.exe

Linux:

  ./rexglue vfs dump /path/to/acv.iso assets
  ./rexglue vfs dump /path/to/title-update update
  cp update/default.xexp assets/
  ./acv

After this you only need to start acv. It opens the Affogato Launcher, which
shows if the game files and the update were found. Windows may warn that the
program is not signed: choose More info, then Run anyway.


Playing
-------

F9 opens the settings in the game. A controller, or keyboard and mouse, work at
once. The keys are listed at https://github.com/Zexyen/venide#keyboard-and-mouse

Saves and settings are in the save folder. To move to a newer version, copy
save, assets and update to its folder. Saves of v0.1.0 and v0.2-beta1 are from
the PS3 version and do not work here.


Bugs and source code
--------------------

https://github.com/Zexyen/venide

Attach the newest file from the logs folder when you report a bug.


Licences
--------

Venide is under the MIT licence, in LICENSE.txt. It does not cover the game. The
licences of the libraries are in the licenses folder. The rexglue program is
under the GNU GPL, see rexglue-NOTICE.txt.
