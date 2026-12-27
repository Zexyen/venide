# Venide: Armored Core V & Verdict Day Findings

Initial binary, firmware import, LV2 syscall, SPU image, middleware, and asset
comparison between *Armored Core V* (`BLUS30516`, NTSC-U) and *Armored Core:
Verdict Day* (`BLUS31194`, NTSC-U) evaluated against
[sp00nznet/ps3recomp](https://github.com/sp00nznet/ps3recomp).

## Architectural Decision

**Layout:** One shared repository (**Venide**), **two separate game executables**
(`venide-acv` and `venide-acvd`) plus a unified launcher (`venide`).

- **Why one shared repo (like Layered, not split like Phobos/Deimos):**
  - Both titles run on the same **Dantelion2** engine (`ACVD` builds out of
    `F:\Build\ACV2_root\ACV\...`) and the exact same middleware stack (FMOD Ex,
    Sony Edge Zlib 1.2.3 SPU, `cellSail`/PAMF, Lua 5.0.2, OpenSSL 0.9.8o).
  - **100% of ACV's 28 imported libraries** and **98.5% (469 / 476) of its
    firmware imports** are identical in ACVD.
  - **64 / 65 LV2 syscalls** are shared (and **100%** are implemented in
    `ps3recomp`).
  - **124 / 129 missing HLE NIDs** in `ps3recomp` are shared across both titles,
    so every HLE fix benefits both games immediately.
  - ACVD natively imports ACV saves (`BLUS30516_00` -> `BLUS31194_00`), which a
    shared VFS / save directory handles cleanly.
- **Why two executables (unlike Layered's single monolithic binary):**
  - Combined PPU scale is **~95,300+ OPD functions (~54 MiB PPC `.text`)** —
    roughly 6.5x Layered's AC3 + Silent Line (~14.5k MIPS functions).
  - Only **1 / 24** embedded SPU ELFs is byte-identical due to the PS3 SDK 3.70
    -> 4.20 bump, so combining into one binary saves almost no code size.
  - `ps3recomp`'s scaffold (`ppu_loader.cpp`, `ppu_hle.cpp`, `ppu_fs.cpp`,
    `ppu_sysprx.cpp`) compiles against a single `ppu_recomp.h` per target. Two
    targets let us consume upstream `ps3recomp` cleanly without patching the
    loader to host two 48k-function images in one process.

---

## Executables & Metadata

Inspected from local NTSC-U dumps (`BLUS30516` and `BLUS31194`):

| Field | ACV Disc `01.00` | ACV Update `01.03` | ACVD Disc `01.00` | ACVD Update `01.02` |
| --- | --- | --- | --- | --- |
| **Title ID** | `BLUS30516` | `BLUS30516` | `BLUS31194` | `BLUS31194` |
| **`NP_COMMUNICATION_ID`** | `NPWR03050_00` | `NPWR03050_00` | `NPWR04749_00` | `NPWR04749_00` |
| **`PS3_SYSTEM_VER`** | `04.0100` | `04.5300` | `04.4600` | `04.5000` |
| **SELF key revision** | `0x0019` | `0x001C` | `0x001C` | `0x001C` (`comp=1`, uncompressed) |
| **ELF size** | 30,257,528 B (28.86 MiB) | 30,608,792 B (29.19 MiB) | 31,446,192 B (29.99 MiB) | 31,513,264 B (30.05 MiB) |
| **`.text` size** | ~25.9 MiB | 26.18 MiB (`0x18F82EC`) | ~27.6 MiB | 27.69 MiB (`0x1A67E14`) |
| **Entry OPD -> code / TOC** | `0x1BB3428` -> `0x10230` / `0x1CB8930` | `0x1C06108` -> `0x10230` / `0x1D0E298` | `0x1D17120` -> `0x10240` / `0x1D9CA50` | `0x1D273F0` -> `0x10240` / `0x1DACEC0` |
| **`PT_LOAD[0]` (R-X)** | `0x10000`, `0x1A9ACE8` | `0x10000`, `0x1AE7FE8` | `0x10000`, `0x1C480E8` | `0x10000`, `0x1C550E8` |
| **`PT_LOAD[1]` (RW-)** | `0x1AB0000`, file `0x2341C0` / mem `0x6517D8` | `0x1B00000`, file `0x239DC0` / mem `0x65F9E0` | `0x1C60000`, file `0x1A5B10` / mem `0x5CC828` | `0x1C70000`, file `0x1A6110` / mem `0x5CCDA8` |
| **OPD descriptors** | 129,699 | 131,124 | 64,296 | 64,348 |
| **Unique OPD functions** | 46,603 | 47,093 | 48,169 | 48,211 |
| **Heuristic frames / `bl` sites** | ~55,999 / 267,681 | ~56,631 / 271,675 | ~61,762 / 292,821 | ~61,847 / 293,431 |
| **Custom `.sprx` modules** | None | None | None | None |
| **PS3 SDK / Compiler** | GCC 4.1.1 (SDK 3.70) | GCC 4.1.1 (SDK 3.70) | GCC 4.1.1 (SDK 4.20) | GCC 4.1.1 (SDK 4.20) |

### Reference SHA-256 Hashes (Inspected Local Dumps)

> Note: The inspected RPCS3 installation has `FsUnboundMapper` loose-load assets
> applied (`modlist.txt`), and the `BLUS31194` `01.02` `EBOOT.BIN` is stored as
> an uncompressed SELF. Verify against clean retail dumps before pinning final
> release hashes.

- `BLUS30516` Disc `01.00` SELF: `7860b4937847e067594673eeccdf9ef91d245060e69bf906f8b878c617f8520b`
- `BLUS30516` Disc `01.00` ELF: `16e853dd189f44ba36f6a13a9ce2ad6ad11314305570950e98e7e52d2879bb7d`
- `BLUS30516` Update `01.03` SELF: `ed6aa18af59d601483adb19c372b969102724cc6c54e8b25832fc3094c5e7cd4`
- `BLUS30516` Update `01.03` ELF: `6adc2112efb2fde0bdf630802388cd24bd0c3465e994bfb54d37481b9fa3d801`
- `BLUS31194` Disc `01.00` SELF: `d832c502b4938e2396b676319b35c997721a8a73c27c354f03974fd5b5e7a884`
- `BLUS31194` Disc `01.00` ELF: `58242fdddb81afdc4ef5ad29cd29efbb4b2886a4dabeba4c456ce02ad3c57b3d`
- `BLUS31194` Update `01.02` SELF: `9727c54305741a21b9cd661a26e0bf0d024e9e9c94c46a7f8d3ace44843123ce`
- `BLUS31194` Update `01.02` ELF: `3fe28771dd4b72a35bc88e86057fdff69223039f791796cd7acfb8817581e24a`

---

## Engine, Middleware & Assets

Both games share the same FromSoftware **Dantelion2** stack:

- **Core engine:** `Dantelion2)PPURuntimeService`, `Dantelion2)SPURuntimeService`,
  `Flver2ModelData`, `DLGcmRingCommandBuffer_Ps3Gcm`, `SmallJob*`,
  `AcvServerInterface`.
  - **Reverse-engineering bonus:** ACVD `01.02` retains **639 source file path
    strings** under `F:\Build\ACV2_root\ACV\...` in `.rodata` (e.g.,
    `FrameWork\Common\File\FileMan.cpp`,
    `FrameWork\Common\Model\Flver\Flver2ModelData.cpp`,
    `FrameWork\Common\SmallJob\*.cpp`, `Source\Network\AcvServerInterface.h`),
    making it a valuable map for both binaries.
- **Audio:** FMOD Ex (`.fev` / `.fsb` banks + 21 FMOD SPURS SPU plugins).
- **Video:** Sony `cellSail` + `cellPamf` playing `.pam` streams (20 in ACV, 25
  in ACVD).
- **Compression:** Sony Edge Zlib `1.2.3.0-PS3-SPU-EDGE` for `.dcx` archives.
- **Scripting:** Lua `5.0.2` (`.lc` compiled bytecode).
- **Crypto / Network:** Statically linked `OpenSSL 0.9.8o` + PSN (`sceNp`,
  `sceNp2`, `sys_net`, `cellNetCtl`, `cellVoice`, `cellMic`, `cellSysutilAvc2`).
  ACVD adds `cellHttp`/`cellHttpUtil`/`cellSsl` for fetching online regulation
  packs (`http://acvd-ps3ww-cdn.fromsoftware.jp/regulation/contents_101.bin`).
- **Asset formats:** Shared Dantelion2 container/data formats (`.dcx`, `.bnd`,
  `.bhd`/`.bdt`, `.flver`, `.tpf`, `.msb`, `.tae`, `.ffx`, `.fmg`, `.emtm`,
  `.mtd`, `boot_shader.bnd`, `debug_shader.bnd`, `filter_shader.bnd`,
  `flver_shader.bnd`, `static_shader.bnd`). ACVD adds `ffx_shader.bnd`,
  `.param`, `.hnav`/`.htr`, and the `BLUS31194_DLC` add-on directory.

---

## LV2 Syscalls

- **ACV `01.03`:** 65 unique syscalls (326 direct sites, 4 indirect)
- **ACVD `01.02`:** 64 unique syscalls (328 direct sites, 4 indirect)
- **Overlap:** 64 / 65 identical; ACV adds only syscall `123`
  (`SYS_RWLOCK_TRYRLOCK`).
- **`ps3recomp` coverage:** **65 / 65 (100%)** already implemented in
  `engine/runtime/syscalls/lv2_register.c` and `ppu_loader.cpp` (including `872`
  `sys_ss_get_open_psid` and `988` `sys_tty_write`).

---

## Firmware PRX Imports & `ps3recomp` HLE Coverage

| Metric | ACV `01.03` | ACVD `01.02` | Shared |
| --- | --- | --- | --- |
| Imported libraries | 28 | 31 | 28 / 28 ACV libs |
| Total imported functions | 476 | 496 | **469 (98.5% of ACV)** |
| Registered in `ps3recomp` HLE | 347 (72.9%) | 361 (72.8%) | — |
| Missing from `ps3recomp` HLE | 129 | 135 | **124 identical** |

### Library Delta

- **ACVD-only libraries (3):** `cellHttp` (20), `cellHttpUtil` (2), `cellSsl` (3).
- **ACVD-only extras in shared libs (2):** `cellMsgDialogOpenErrorCode`
  (`cellSysutil`), `sys_net_abort_socket` (`sys_net`).
- **ACV-only imports (7):** `cellMicInit`, `cellMicEnd`, and 5 `sys_net` NIDs
  (including `sys_net_show_ifconfig`).

### Missing HLE NID Priority Breakdown

1. **Boot / Runtime Priority (shared — fix once in `port/common/venide_hle.cpp` or upstream `ps3recomp`):**
   - `sysPrxForUser` (19): `sys_initialize_tls`, `sys_ppu_thread_get_id`,
     `sys_ppu_thread_exit`, `sys_spinlock_*`, `sys_mmapper_*`,
     `sys_prx_load_module*`, `sys_spu_image_close`, `_sys_process_atexitspawn`,
     `sys_process_is_stack` (several already exist in `ps3recomp` runtime and
     only need NID registration/wrappers).
   - `cellSpursJq` (10) + `cellSpurs` (3): `_cellSpursCreateJobQueue`,
     `cellSpursShutdownJobQueue`, `cellSpursJoinJobQueue`,
     `cellSpursJobQueuePort2Sync`, `cellSpursJobQueueAttributeSetSubmitWithEntryLock`,
     `cellSpursLFQueueDetachLv2EventQueue`, `_cellSpursLFQueuePushBody`,
     `cellSpursTaskAttributeSetExitCodeContainer`.
   - `cellSail` (25) + `cellPamf` (2): `.pam` video/audio playback adapters and
     future objects (`cellSailGraphicsAdapter*`, `cellSailSoundAdapter*`,
     `cellSailFuture*`, `cellSailPlayer*`).
   - `cellGcmSys` (1): `_cellGcmFunc15` (`0x3a33c1fd`).
   - `sys_fs` (3): `cellFsRmdir`, `cellFsSdataOpenByFd`, `cellFsFsync`.
   - `cellSysutil` (2–3): `cellSaveDataFixedDelete`, `0x7f21c918`, and
     `cellMsgDialogOpenErrorCode` (ACVD).
   - `cellSysutilAvconfExt` (4), `sys_io` (1: `cellKbRead`), `cellUserInfo` (1).
2. **Online / Optional (stubbable for offline bring-up):**
   - `sceNp` (16), `sceNp2` (6), `sceNpCommerce2` (1), `sys_net` (12 shared + 5
     ACV / 1 ACVD), `cellHttp` (8 ACVD) + `cellHttpUtil` (1 ACVD),
     `cellVoice` (4), `cellMic` (2), `cellSysutilAvc2` (1),
     `cellJpgEnc` (6), `cellPngEnc` (6).

---

## Embedded SPU Images

Both games embed **24 SPU ELFs** (~374 KiB total each) and **no Havok/physics
SPU jobs**:

| Subsystem | Count | ACV `01.03` | ACVD `01.02` | Parity |
| --- | --- | --- | --- | --- |
| **Dantelion2 GCM Ring Dispatcher** (`DLGfxCommandDispatcher_Ps3Spu`) | 1 | 79,716 B (`0x01A20380`) | 80,100 B (`0x01B87900`) | Same role; SDK 3.70 vs 4.20 |
| **Sony Edge Zlib 1.2.3.0 Inflate** | 1 | 45,792 B (`0x01A06C00`) | 42,964 B (`0x01B9D200`) | Same role; SDK 3.70 vs 4.20 |
| **`SpursTaskDmaCopy_PS3_MASTER`** | 1 | 4,436 B (`0x01A33B80`) | 4,436 B (`0x01B9B200`) | **Byte-for-byte identical** |
| **FMOD Ex SPURS** (mixer, ADPCM/RAW codecs, 18–19 DSP plugins) | 21 | SDK 3.70 (`PS3_SPURS_Master`, incl. NeuralTHX) | SDK 4.20 (`fmod_*_pic`) | Same DSP/codec architecture; rebuilt as PIC |

`ps3recomp`'s `build_spu_workloads.py` registers SPU ELFs by FNV-1a-64 content
fingerprint, so each game target compiles and registers its own 24 SPU ELFs
cleanly without cross-title interference.

---

## ACV (`BLUS30516` `01.03`) Boot Bring-Up Fixes

All four bring-up blockers live in the shared Dantelion2 layer
([port/common/venide_hle.cpp](../port/common/venide_hle.cpp) and
[port/common/venide_runner.cpp](../port/common/venide_runner.cpp)) and apply to
Verdict Day as well:

1. **`_cellGcmInitBody` 4 KiB Init FIFO Offset (`0x15BAE46B`)**: Real PS3
   `libgcm_sys` reserves `ioAddr + 0x0000..0x0FFF` for the hardware init buffer
   and places `begin`/`current` at `ioAddr + 0x1000`. Dantelion2 pads `+0x7000`
   from `begin` expecting to reach IO offset `0x8000` for
   `DLGfxCommandDispatcher_Ps3Spu`. Placing `JUMP 0x1000` at `ioAddr + 0` and
   shifting `begin`/`current`/`end`/`put`/`get` by `+0x1000` aligns the SPU's
   `put` writes with the RSX FIFO walker so sync fences (`label 0xFF`) complete.
2. **SPU Ring Buffer vs Host Auto-Recycler (`GCM_FIFO_SEGMENT=0x8000`)**: Once
   `DLGfxCommandDispatcher_Ps3Spu` takes over the 1 MiB FIFO (`0x19008000..`),
   `cellGcmSys`'s PPU auto-recycler was resetting `put`/`get` to `0x8000` mid-stream.
   Defaulting `PS3RECOMP_GCM_SPU_PUT_KICK=1` and `GCM_FIFO_SEGMENT=0x8000` keeps
   the auto-recycler off the SPU-owned ring and yields zero FIFO resyncs at a
   steady 30 FPS.
3. **Disc Patch Detection (`cellGameBootCheck`/`PatchCheck`/`DataCheck`/`ContentPermit`)**:
   ACV `01.03` requires `CELL_GAME_ATTRIBUTE_PATCH` (`0x1`) from `cellGameBootCheck`
   and `/dev_hdd0/game/BLUS30516/USRDIR` from `cellGamePatchCheck` ->
   `cellGameContentPermit` so Dantelion2 mounts `bind/patch.bnd` (v`0x101`
   `keyguide.bin`/`skeyguide.bin`, updated menus/params). Without it, `01.03`
   reads disc `01.00` `skeyguide.bin` (v`0x100`) and corrupts menu state. Our
   override also avoids creating directories inside read-only `PS3_VFS_ROOT` /
   `PS3_HDD0_ROOT`.
4. **`cellSaveDataListLoad2` `OK_LAST` Handling (`0x1DFBFDD6`)**: ACV's `funcList`
   lists the saves and returns `CELL_SAVEDATA_CBRESULT_OK_LAST` (`1`) whether or
   not one exists. That ends the call with `CELL_OK`; going on to `funcStat`
   makes a finished save fail to load (black screen after the offline notices).
   Fixed in the engine's `cellSaveData.c`, no port override.
   Two more things only a finished save reaches: ACV's DLC tables
   (`param/*.bin.edat`) need a licence, so without one `npDrmIsAvailable` says so
   and the game uses the disc's, and `ps3_fs_hide_path` hides the DLC's re-sorted
   `image/partsthumbnail` sheets that would no longer match them. The menus' blur
   chain re-lays one buffer (352x182, then 160x90) and reads the old image in the
   first draw; `rsx_draw_engine.c` keeps it as `prev` until that draw is done
   (yellow World Menu, green garage without it).
5. **Edge Zlib SPU `CellSpursLFQueue` (`0x011EE38B` & `0x8A85674D`)**: Decoded
   directly from lifted SPU `image=1` (`spu_0000_at_01A06C00`): `m_pop2` at
   `+0x00`, `m_pop` at `+0x06`, `m_push` at `+0x08`, `m_size` at `+0x10`,
   `m_depth` at `+0x14`, `m_buffer` at `+0x18`, `m_direction` at `+0x24`, and
   the 15-slot waiter ring at `+0x30` (`(head<<10)|(head2<<5)|tail` mod 30).
   Implementing `_cellSpursLFQueueInitialize` and `_cellSpursLFQueuePushBody`
   enables all 4 SPU DCX decompression workers (~0–1 ms per asset). All lockline
   mutations run under `spu_lockline_lock()` using direct `vm_base` big-endian
   accessors + `spu_coh_notify_write()` (never calling `vm_write*` while holding
   `spu_lockline_lock()`, which would self-deadlock on SPU-reserved lines).
6. **`cellSail` + `cellPamfReader` Lifecycle (`port/common/venide_hle.cpp`)**:
   ACV's background menus (`inisettings_bg.pam`), opening (`acv_opening.pam`),
   chapter intro (`chap00_movie.pam`), and tutorial clips (`tu_move.pam`) use
   Sony `cellSail` + `cellPamf`. Implementing the `CellSailPlayer` state
   machine (with `CELL_SAIL_EVENT_ES_OPENED = 9`), `CellSailFuture`, adapter
   stubs, and `cellPamfReader*` overrides lets every movie initialize, play, and
   stop cleanly without hanging scene transitions.
7. **Leak-Free 512-Slot `cellSpursEventFlag` Pool (`port/common/venide_hle.cpp`)**:
   Dantelion2 allocates 65+ transient taskset event flags across heap addresses
   during asset streaming, exhausting `ps3recomp`'s 64-slot non-recycling pool.
   A 512-slot pool that recycles on `cellSpursEventFlagDetachLv2EventQueue` and
   chains `g_spu_line_commit_hook` / `g_rsx_main_release_hook` eliminates
   `CELL_SPURS_TASK_ERROR_NOMEM` stalls.
8. **`cellOskDialog` Native Keyboard Typing (`port/common/venide_hle.cpp`,
   `port/common/venide_input.cpp`)**: ACV/ACVD call `cellOskDialogLoadAsync`
   directly without `cellOskDialogInit` and listen on sysutil slot 3 for `0x502`
   (`LOADED`), `0x503` (`FINISHED`), and `0x504` (`UNLOADED`). The player types
   on the host keyboard (SDL text events on Linux, `WM_CHAR` on Windows); the
   panel over the game picture shows the prompt and the text (drawn by the Vulkan
   backend's `set_overlay` on Linux, an owned popup on Windows, nothing on macOS
   yet), Enter confirms, Esc cancels. A pad can spell too: up/down changes the
   last letter, right adds one, left deletes, Cross confirms, Circle cancels.
   Keys and pad buttons stay off `cellPad`/`cellKb` meanwhile. `FINISHED` is queued from the
   title's own `cellSysutilCheckCallback` poll. `VENIDE_OSK_TEXT`, or a run
   with no window, answers at once (falling back to the title's default text,
   then `"Raven"`) so unattended runs never wait on a keyboard.
9. **Thread-Safe SPURS Task Dispatch & Priority Event Queues (`engine` fork `Zexyen/ps3recomp@venide`)**:
   Replaced racy globals `g_ydkj_real_taskset_ea` / `g_ydkj_real_taskid` in
   `cellSpursCreateTask` with `spu_workload_dispatch_async_for_task()` so
   concurrent DCX decompression tasksets never signal the wrong taskset, and
   ordered `sys_event_queue_receive` wakeups by PPU thread priority.
10. **Inline Jump-Table Discovery Fix (`engine/tools/ppu_lifter.py`)**:
    `_scan_lo()` in `discover_jump_tables()` previously treated inline `.word`
    jump tables placed immediately after a `bctr` (e.g. `0x0021A508` after
    `0x0021A504 bctr`) as function boundaries, leaving 164 inline jump tables
    unrecognized across ACV's 109,570 lifted functions and causing stack
    corruption + `DLConditionSignal` panics right after `Ac4SortieScene`. Fixing
    `_scan_lo()` reduced unrecognized inline jump tables from 164 -> 0 and
    eliminated all panics and NULL indirect calls.
11. **28 Embedded `JOBCRT Ver13` SPURS Job Binaries (`scripts/lift_spu_jobs.py`)**:
    In addition to the 24 ELF-header SPU images, ACV `EBOOT.elf` embeds 28 raw
    Sony SDK `JOBCRT Ver13` SPURS job binaries (`0x01A21F00`..`0x01AA9E00`),
    including **Edge Geometry** (`0x01A25580`, 44,064 B) and `AppJobQueue`
    animation/IK/TOD/collision jobs. `scripts/lift_spu_jobs.py` wraps each at
    `LS 0x0`, lifts all 28 with `spu_lifter.py`, and registers both `+0x50` and
    `+0x40` FNV-1a-64 fingerprints in `jobmods_register.c` (`52` embedded +
    optional local `flashMP3.pic` = `53` total lifted SPU images in
    `venide-acv`, 0 SPURS job misses).
12. **`cellSpursJq` (`AppJobQueue` + `EdgeGeometry_JobQueue`) (`port/common/venide_hle.cpp`)**:
    Populated the real big-endian guest `CellSpursJobQueue` (`+0x10 = ring_ea`,
    `+0x14/+0x16 = depth`, `+0x7A = 1` `isSubmitWithEntryLock`, `+0x580..0x5FF`
    port bitmap) and `CellSpursJobQueuePort` (`+0x18 = descBuf`, `+0x1C = numDesc`,
    `+0x1E = sizeDesc`, `+0x20 = jq_ea`) structures decoded from `spu_0001`.
    A background worker woken by `g_spu_line_commit_hook` pops SPU-pushed Edge
    Geometry jobs, runs them via `spu_workload_dispatch_job()`, and signals
    `CellSpursJobQueueSemaphore` at `port + 0x00`. Over **268,000 live Edge
    Geometry jobs** execute across the Prologue (`m0299`), patching every RSX
    JTS hole cleanly (`0` FIFO resyncs, `0` panics, `0` halts, `0` misses).

13. **Vulkan Depth-Only Z-Prepass Binding (`engine/libs/video/rsx_vulkan_backend.c`)**:
    Dantelion2's 283-draw Z-prepass (`rt_sel = 0`, `clip = 1024x720`) pairs the
    real `1280x720` depth buffer (`zeta 0x00DD0000`) with a cached `1024x1024`
    placeholder color target (`A 0x00000000`). `vk_eng_draw()` previously
    required `zo->w >= rt0->w && zo->h >= rt0->h` (`720 >= 1024` -> false) and
    substituted `scratch_depth`, leaving `0x00DD0000` at `1.0` so the skybox
    (`z = 1.0`, `GL_LEQUAL`) painted over all 259 opaque 3D world draws. Keeping
    `zo` bound and clamping framebuffer dimensions to `min(color, depth)` when
    depth/stencil is active restores full 3D depth occlusion across the entire
    city, helicopters, and player AC.
14. **Main-Memory AC Paint Texture Readback (`engine/libs/video/rsx_draw_engine.c` & `cellGcmSys.c`)**:
    Dantelion2 bakes customized AC part paint/camo/weathering/emblem textures
    (23 surfaces: `512x256`, `1024x512`, `512x512`, `256x256`, `128x128`,
    `64x64`) into a `CELL_GCM_LOCATION_MAIN` scratch render target
    (`1:0x00100000`) and reads them back from main memory to DXT-compress into
    VRAM without issuing a 2D RSX transfer. Adding
    `rsx_draw_engine_sync_main_surfaces()` (called before RSX fence/label
    writes `0x50`/`0x6C`/`0x1D70`/`0x1D74` and before replacing a dirty
    `location == 1` surface, zero-cost when none are dirty) restores full
    metallic/painted AC part textures on the player Armored Core.

### Prologue Fixes After Release v0.1.0

1. **Scan Mode drew flat orange (`engine/libs/video/cellGcmSys.c`)**: the FIFO
   walker also passed the 2D engines' words (surface, inline transfer, scaled
   blit) to the 3D draw engine, which does not see the subchannel. A scaled
   blit's `OUT_SIZE` (`0x314`) became the blend factor, and unknown factors
   count as `ONE`, so the scan wave's tint replaced the scene. Only words for
   the 3D object (`0x31337000`) reach the draw engine now.
2. **Movies (`port/common/venide_movie.cpp`)**: `cellSail` played the
   lifecycle but never delivered a picture. The clips are MPEG-2 in PAMF; they
   are now demuxed here and decoded by FFmpeg's `mpeg2video`, loaded at run time.
   Releases bring `libavcodec` and `libavutil` built with that decoder alone.
   Without FFmpeg the movies stay black, as before.
3. **Stutter while shooting in releases (`engine/runtime/spu/spu_interp.c`)**:
   releases leave out the lifted `flashMP3.pic`, so FMOD's MP3 decoder is
   interpreted, and the mixer missed its deadline when effects joined the music.
   The interpreter now runs straight-line code from decoded instructions and is
   compiled with the SPU vector flags. On the street, one 7 s recording went from
   101 drop-outs (v0.1.0, on a loaded machine) to none, shooting included.
4. **Crash at the end of the tutorial (`engine/runtime/spu/spurs_job.c`)**: a
   thread's SPURS job context stayed registered for reservations after the
   thread ended. The tutorial's end starts 21 short-lived job chains, and once
   their threads were gone a guest store walked freed memory.
   `spurs_job_thread_end()` releases the context.
5. **Jobs that were skipped (`scripts/lift_spu_jobs.py`, `cellSpurs.c`)**: jobs
   without the `JOBCRT` tag are lifted too, and job chains run the `JOBLIST`
   command. `PS3RECOMP_SPURS_JOB_EVENTS=0` stops completion events that a real
   job sends itself. The lifted sources are not in git: run
   `build_venide.py lift --spu` again before a release.

Known: a job chain that is shut down while waiting on its guard keeps its thread
for up to 20 s (`chain gives up` in the log).

---

## ACV Audio Bring-Up & Performance Optimization

### Live Gameplay Audio (BGM + Radio Voice + SFX)

Three independent issues prevented audio playback and muted the mixer after boot:

1. **PS3 Firmware `flashMP3.pic` + SPU PIC DSP Plugin Execution (`port/common/venide_runner.cpp`, `scripts/build_venide.py`, `engine/runtime/spu/spu_channels.c`)**:
   - FMOD Ex loads `/dev_flash/sys/external/flashMP3.pic` during audio startup;
     without `PS3_DEV_FLASH` pointing at a dumped `dev_flash` directory, FMOD
     never calls `cellAudioPortStart`. Both `venide_runner.cpp` and
     `build_venide.py` now auto-detect `dev_flash` next to `PS3_HDD0_ROOT` or
     in `~/.config/rpcs3/dev_flash`.
   - FMOD's SPU mixer (`image=4`, `spu_0003_at_01AA1200`) DMA-loads
     runtime-relocated PIC codec/DSP plugins (`spu_0005..spu_0023` and
     `flashMP3.pic`) into `.bss` (`LS 0x14700..0x1CBFF`, e.g. `0x15AE0`,
     `0x1C458`, `0x16088`, `0x19548`). All 19 embedded FMOD PIC plugins plus
     optional local `/dev_flash/sys/external/flashMP3.pic` are now lifted as
     native relocatable SPU overlays (via `--pic-overlays`, `--extra-pic`,
     `--return-entries` for `spu_0003`/`spu_0004`, `.ctors`/`.fixup` target
     discovery, and `spu_overlay_register_sig_reloc()`). `SPU_INTERP_UNLIFTED=1`
     remains defaulted only as a fallback when optional local `flashMP3.pic`
     was absent at lift time (and `SPU_INTERP_UNLIFTED=0` is now honored
     cleanly to disable the interpreter).
2. **`CELL_SYSUTIL_BGMPLAYBACK_STATUS` Inversion (`engine/libs/system/cellSysutil.h`)**:
   - PS3 SDK defines `CELL_SYSUTIL_BGMPLAYBACK_STATUS_PLAY = 0` and
     `CELL_SYSUTIL_BGMPLAYBACK_STATUS_STOP = 1`; upstream `ps3recomp` had them
     inverted (`STOP = 0`, `PLAY = 1`), causing ACV's `FMOD BGM status query
     thread` to assume XMB custom music was active and suppress game BGM.
3. **`cellSaveDataAutoLoad2` `NODATA` Return Code (`port/common/venide_hle.cpp`)**:
   - When `BLUS30516GAMEDAT0C8` (Options/System save) does not yet exist on
     disk (`isNewData = 1`), ACV's `funcStat` returns
     `CELL_SAVEDATA_CBRESULT_ERR_NODATA (-4)`. Upstream `cellSaveDataAutoLoad2`
     mapped `NODATA` to `CELL_OK (0)`, causing ACV to parse an uninitialized
     buffer as a valid Options save (`Music Volume = 0`, `Effects Volume = 0`,
     `Voice Volume = 0`, `Vibration Function = 183`) and mute all channels
     ~19 s after boot. `hle_venide_cellSaveDataAutoLoad2` now returns
     `CELL_SAVEDATA_ERROR_CBRESULT (0x8002B401)` when no `PARAM.SFO` exists and
     the upstream handler returned `0`, matching Dantelion2's status decoder
     (`func_01534990`).

**Verified result:** Continuous live audio (BGM, menu SFX, radio voice, weapon/engine
SFX) across Title (`0.53` peak), Setup (`0.49` peak), and live 3D Prologue `m0299`
(`0.35–0.52` peaks across 8,100+ non-zero 8 KiB PCM blocks, 4 blocks buffered
ahead, real SDL2 audio output).

### Performance Optimizations (6–7 FPS -> Locked 30 FPS on Live Prologue `m0299`)

| Area | Key Changes | Location | Impact |
| --- | --- | --- | --- |
| **Vulkan Render Pass Coalescing, Target Pool & Zero Depth Readbacks** | Coalesces consecutive draws into one active `VkRenderPass`, expands target/depth pool to 24 slots, adds GPU-side `vk_eng_depth_as_color()` (eliminating CPU depth readbacks), batches color snapshots & texture layout barriers, defers snapshot destruction to `vk_eng_flush()`, and runs async Wayland present (`PS3RECOMP_RSX_PRESENT_THREAD=1`, depth `2`). | `engine/libs/video/rsx_vulkan_backend.c`, `rsx_draw_engine.c`, `port/common/venide_runner.cpp` | `0` depth readbacks per frame, ~10x fewer Vulkan submits, `stage_ms avg ~0.04 ms`. |
| **RSX Draw Engine & SIMD Vertex Compacting** | Contiguous-page fast FIFO loop (`gcm_rsx_process_fifo_unlocked`), instant RSX FIFO JTS wakeup, direct-indexed `rsx_vertex_remap_build`, VP/FP bytecode caches, batched UBO dirty-tracking, plus SSE4.1 (`FLOAT`/`UNORM8`/`UINT8`/`SNORM16`) and runtime-dispatched hardware F16C `_mm_cvtph_ps` (`HALF` n=2/3/4) in `rsx_vertex_fetch_many`. | `engine/libs/video/cellGcmSys.c`, `rsx_draw_engine.c`, `rsx_vertex_compact.c` | Cuts vertex fetch CPU cost by ~20% across 63M+ vertices / 5 s; `fifo` time ~2.6 s / 5 s (~40% RSX idle headroom). |
| **SPU Lifter Static Constant Propagation (`--const-rodata` + `leaf_clobbers` + `--merge-chunks`)** | Embeds read-only `.rodata` loads as `spu_const128(...)`, runs forward fixed-point constant-operand propagation across intra-function CFGs and statically proven `leaf_clobbers` across tiny leaf `brsl` helpers, and merges chunks into single C functions (`-DSPU_FAST_CHANNELS` + AVX2/FMA/F16C `-O2`). Folds **100%** of `spu_shufb`s in `spujob_01` hot functions (`func_00008080`: 143/143, `func_000045E0`: 73/73, `func_00000B60`: 38/38). | `engine/tools/spu_lifter.py`, `build_spu_workloads.py`, `scripts/lift_spu_jobs.py`, `scripts/build_venide.py`, `cmake/VenideGame.cmake` | Shrinks `spujob_01` hot code by 20–31% and drops Edge Geometry execution from ~80+ us/job down to **32 us/job**. |
| **SPU SIMD Helpers, Exact `SPU_FLOAT_RZ` Fast Path & Inline Fast Channels** | AVX2+FMA `spu_helpers.h` + exact 7-instruction `_mm_mul_ps` `SPU_FLOAT_RZ` fast path with branchless `f64x4` fixups and 2-instruction `zero-product` bypass, word-aligned `spu_shlqbyi`/`spu_rotqbyi`, SIMD `spu_gb*`/`spu_fsm*`, inline `-DSPU_FAST_CHANNELS` (`MFC_LSA/EAH/EAL/Size/TagID/WrTagMask/WrTagUpdate`, `MFC_RdTagStat/RdTagMask/RdAtomicStat`), and `spu_float_mode_pin_thread()`. | `engine/runtime/spu/spu_helpers.h`, `cmake/VenideGame.cmake` | Eliminates `spu__x8_rz_fm_fix` and `spu_rdch` from CPU profile; halves `spu_wrch` overhead. |
| **Parallel 4-Worker `cellSpursJq` Pool & Self-Verifying `JOBCRT Ver13` `.text`/`.rodata` Reuse** | 4-worker `EdgeGeometry_JobQueue` pool (`VENIDE_JQ_WORKERS=4`, matching `DLSpursManager`'s `nSpus=4` Edge rings) with lock-free `raw0` entry peek before `g_jq_pop_mu`, 4-qword spot signature in `spu_workload_dispatch_job`, thread-local `s_job_ctx` preserving `dcache_id`/`coh_listed`, and post-run `memcmp`-verified skip-copy of immutable `[0x220..ro_hi)` (~1.3 KiB restored vs 44.1 KiB). | `port/common/venide_hle.cpp`, `engine/runtime/spu/spurs_job.c`, `spu_workload.c` | Sustains 400,000+ Edge Geometry jobs / 5 s (~2,580 jobs/frame) at **32 us/job** with `0` FIFO resyncs. |
| **Lock-Free SPU/PPU Coherency, `spu_ch_wake` Dekker Fast Path & Interpreter Page Bitmap** | Enables `--resv-open-count` (`PS3RECOMP_PPU_RESV_OPEN_COUNT=1`) and `PS3RECOMP_SPU_LIVE_HOLDERS=1`, adds Dekker `ch_waiters` fast path in `spu_ch_wake()` (eliminating `pthread_rwlock` + `pthread_cond_broadcast` while holding `spu_lockline_lock()`), short spin before `clock_gettime` in `spu_lockline_lock()`, 64-bit bloom filter in `spu_taskset_line_committed()`, inline `spu_coh_span_reserved()` in `mfc_do_transfer` PUTs, 256-bit lifted-1KB-page fast reject in `spu_interp_run_until()`, and AVX2+FMA PPU VMX (`ppu_vmx.h`). | `engine/runtime/spu/spu_channels.c`, `spu_coherency.c`, `spu_coh_bitmap.h`, `spu_dma.h`, `spu_interp.c`, `spu_workload.c`, `engine/runtime/ppu/ppu_vmx.h` | Cuts `coh_resv` 3x, eliminates lock-line contention spikes, and eliminates per-instruction `spu_lifted_lookup` overhead in FMOD's interpreted PIC DSP. |
| **Adaptive Flip Pacing & Quiet Non-TTY Logging (`PS3_VERBOSE=0`)** | Defaults `PS3RECOMP_GCM_FLIP_PACING=adaptive`, `GCM_HANDLER_THREAD=1`, `PS3RECOMP_USLEEP_SPIN_US=64`, and `PS3_VERBOSE=0` (avoiding `ps3_log_verbose()`'s non-TTY stderr firehose that previously spammed ~157k `fprintf`+`fflush` calls/sec across one `FILE` lock when launched from GUI/Steam/pipes). | `port/common/venide_runner.cpp`, `port/launcher/venide_main.cpp`, `scripts/build_venide.py` | Prevents 48 ms frame quantization snaps and eliminates `stderr->_lock` serialization (log drops from 190 MB -> 805 KB). |
| **Native Relocatable SPU PIC Overlays (FMOD DSPs + `flashMP3.pic`)** | Adds `--pic-overlays`, `--extra-pic` (optional local `dev_flash/sys/external/flashMP3.pic`), and `--return-entries` for FMOD mixers (`spu_0003`/`spu_0004`); adds `.ctors`/`.dtors`/`.init_array`/`.fini_array` + `.fixup` target discovery in `find_spu_functions.py`; adds `spu_overlay_register_sig_reloc()`, a 256-bit signature bloom filter + `g_spu_ovl_has_ea` gate in `mfc_do_transfer()`, and `resident_code` dispatch in `spu_dispatch_mt.c`; fixes `SPU_INTERP_UNLIFTED=0` parsing. | `engine/runtime/spu/spu_channels.c`, `spu_coh_bitmap.h`, `spu_dma.h`, `spu_dispatch_mt.c`, `spu_workload.h`, `engine/tools/find_spu_functions.py`, `build_spu_workloads.py`, `scripts/build_venide.py` | Eliminates all SPU interpretation (`49.6M steps/s` idle mixer and `37.7M–56.5M steps/s` live BGM -> **0**); cuts FMOD SPU mixer thread CPU by **85.9%** (`14.61s` -> `2.06s` over 20s, **7.1x faster**; total process CPU `38.88s` -> `26.34s`, **-32.3%**); zero Edge Geometry worker regression (`0.56–0.57s` vs `0.59s`); verified under `SPU_INTERP_UNLIFTED=0` across live `bgm.fsb` MP3 playback with exact audio-peak parity and `0` `SPU_DISPATCH_CACHE=shadow` mismatches (`53` lifted SPU images total in `venide-acv`). |

**Measured Performance (ACV `BLUS30516` `01.03`, Ryzen 7 7800X3D + RADV RX 9070 XT, Vulkan Guest Shaders + Live SDL2 Audio, `PS3_VERBOSE=0`):**
- **Menus / Title / Setup:** **60+ FPS** (`62.4–62.6 fps` paced on Wayland swapchain, `fifo` ~230 ms / 5 s).
- **Prologue Intro Cutscene (`m0299`):** **30.2–31.8 FPS** (up from ~10–12 FPS baseline).
- **Live Playable 3D Prologue Street (`m0299`):** **30.6–31.4 FPS** across 5 consecutive 5-second windows (`153–157 frames/5s`, **31.2 FPS** steady — locked to ACV's 30 FPS / 32 ms vblank cap, up from **~1.8 FPS** initial and **6–7 FPS** previous commit; `~404K` Edge Geometry jobs / 5 s at **32 us/job**, `65.9M` vertices / 5 s, `~2.0 s / 5 s` RSX idle headroom, `0` FIFO resyncs).

### Arbitrary Frame Rate Support, Logic Decoupling & Phase 4 RSX/SPU Optimizations

| Phase / Area | Key Changes | Location | Verified Result |
| --- | --- | --- | --- |
| **Phase 1: Engine Arbitrary Flip Pacing & Present Modes** | Adds `cellGcmSetTargetFps()` / `PS3RECOMP_GCM_TARGET_FPS` rational period pacing (`cellGcmSys.c`), Vulkan present-mode selection (`PS3RECOMP_VK_PRESENT_MODE=fifo\|mailbox\|immediate\|fifo_relaxed`), exact rational 60.000 Hz VBlank ticker (`venide_runner.cpp`), and launcher Frame Rate Limit (`Native 30` / `60` / `90` / `120` / `144` / `165` / `240` / `Unlimited`) & VSync (`On` / `Mailbox` / `Off` / `Adaptive`) controls. | `engine/libs/video/cellGcmSys.c`, `rsx_vulkan_backend.c`, `port/common/venide_runner.cpp`, `port/launcher/*`, `scripts/build_venide.py` | Razor-sharp `30.0`, `60.0` (13 consecutive 5s windows at `300/5.0s`), and `6,500+` FPS menu pacing; `test_gcm_flip_pacing` (`fixed` & `adaptive`), `test_gcm_flip_status`, and `test_gcm_last_flip_time` all pass. |
| **Phase 2 & 3: ACV (`01.03`) Decoupling & ACVD (`01.02`) Parity Blueprint** | Forces `DLDefaultFlipController_Ps3Gcm` mode `5` (unlocked flip interval), replaces `WaitVBlank` with a hybrid sleep+spin pacer for arbitrary targets (`native`/30/60/120/unlimited), clamps `WorldImpl::Update` `dt` (`1e-4..0.1 s`), scales `func_00D81750` frame windows by `30.0f * dt`, and dynamically patches 4 exclusive `.rodata` per-frame constants (`0x01BD378C` `1 - 0.99^(30dt)`, `0x01BD3794` `1 - 0.97^(30dt)`, `0x01BD7020` `0.80^(30dt)`, `0x01BE59A4` `dt * 0.5`). Documents exact ACVD (`BLUS31194` `01.02`) parity blueprint in `acvd_hooks.cpp`. | `port/acv/acv_hooks.cpp`, `port/acvd/acvd_hooks.cpp` | Live 3D Prologue intro cutscene (`m0299`) runs at **72–75.4 Hz** `WorldImpl::Update` (**76–82 Hz** with 6 JQ workers) with **`sim_time = 5.00–5.01 s` per `5.0 s` wall clock** (exact 1:1 real-time speed). |
| **Menu Key Repeat in Real Time (ACV & ACVD)** | `AppPad::Update` (ACV `0x001FBF48`, ACVD `0x00F8B268`) counts frames while a button is held: 15 before the first repeat, then 5 (it fires on the frame after). The `WaitVBlank` hook rewrites both counts each frame (ACV `0x01D12A18`/`0x01D12A1C`, ACVD `0x01DF5590`/`0x01DF5594`) for the measured frame time and the flip mode the game asked for (`1` = 60 fps, `2` = 30 fps). | `port/common/menu_repeat.h`, `port/acv/acv_hooks.cpp`, `port/acvd/acvd_hooks.cpp` | World Menu at 165 fps: 27.5 -> 9.9 moves/s (native 10.0). Workshop, a 30 fps screen: 4.9 moves/s, as native. `test_menu_repeat` passes. |
| **Phase 4A: Triple-Buffered Async Vulkan Batching & Dynamic UBO Descriptor Cache** | Replaces single-slot synchronous `vk_eng_flush()` with `VK_EB_SLOTS = 3` per-slot command buffers/fences/ring buffers/descriptor pools and deferred destroy lists; converts VS/PS UBO bindings to `VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC` with a per-slot 256-entry direct-mapped descriptor set cache, once-per-command-buffer `vkCmdBindIndexBuffer` (`firstIndex`), and 1-entry MRU framebuffer cache. | `engine/libs/video/rsx_vulkan_backend.c` | Live 3D street (`m0299`, ~480k draws / 5s): `flush` `-24..44%`, `present` `88 -> 7 ms` (`-92%`), `desc` `159 -> 68 ms` (**84.4% cache hit rate**), `2` flushes/frame (`ring=0`, `max=0`). Boot/menus: `3,975 -> 6,500+ fps` (`+64%`). |
| **Phase 4B: Fused RSX u16 Index Remap, Zero-Copy Triangles & Dirty-Range VS Constants** | Fuses single-batch u16 index decode + direct-indexed remap + `[plain_first, plain_last]` tracking in `dc_fetch()`, passes `occurrence_to_unique` directly on `TRIANGLES` with zero cuts, tracks `[vp_const_lo, vp_const_hi]` dirty VS constant slices (skipping unchanged `bind_vs_constants`), collapses 4 texture-unit loops in `eng_pipeline_get()`, adds bit-exact SSE4.1 `FLOAT`/`SNORM16`/`CMP32` fast paths, and enables `-O3` on the 5 hottest RSX/SPU runtime C files. | `engine/libs/video/rsx_draw_engine.c`, `rsx_vertex_compact.{h,c}`, `engine/CMakeLists.txt` | Live 3D street (`m0299`): `idx` `63 -> 19 ms` (`-70%`), `cb` `130 -> 76 ms` (`-42%`), `tex` `222 -> 174 ms` (`-22%`), `fetch` `781 -> 705 ms` (`-10%`), total `rsx-fifo` `18.8 -> 16.17 ms/frame` (**62 FPS RSX budget**; `43%` RSX idle headroom waiting on Edge SPU jobs). |
| **Phase 4C: SPU Channel & Decrementer Hot-Path Cleanup** | Skips `spu_lockline_lock()` on `SPU_WrEventAck(0)` (eliminating ~1B no-op lock/unlocks from `spu_0001` `0x06008`), gates `g_spu_putllc_count++` behind diagnostic mode (removing per-`PUTLLC` cache-line bouncing), skips `mfc_for()` in `spu_rdch`, and replaces two 64-bit divisions in `SPU_RdDec` with a 128-bit multiply-shift. | `engine/runtime/spu/spu_channels.c`, `spu_workload.c`, `spurs_job.c` | `test_spu_decrementer` (4/4) and `test_spu_lockline_peer` (107/107) pass. Live 3D street `m0299` remaining ceiling is **Edge Geometry SPU work** (`~2,580 spujob_01 jobs/frame` = `~82 ms` CPU work across 4 workers; `~31.2 FPS` street, `~75 FPS` intro). |
| **Phase 4D: `spu_0001` No-Op Commits & Deeper Job Descriptor Buffer** | `spu_0001`, the game's command interpreter, is the serial limit of the unlocked street: it samples the producer pointer at `0x020F0D00` with `GETLLAR`/`PUTLLC` for almost every command, and 46% of its ~70k `PUTLLC`s a frame rewrite the bytes already there. `PS3RECOMP_SPU_NOOP_COMMIT=1` completes those without the lock, copy, notify and commit hooks when no other SPU holds the line. The job port's descriptor buffer goes from 512 to 1024 entries (`VENIDE_JQ_DESC_COUNT`), as the queue peaks near 800. | `engine/runtime/spu/spu_channels.c`, `spu_coherency.c`, `port/common/venide_hle.cpp` | `test_spu_lockline_peer` 118/118 in all four switch combinations. Street `m0299` at 720p, 120 fps limit, 6 workers: medians 63.2 -> 68.9 fps (4 runs before, 8 after); run to run spread is several fps. Measured one at a time: +3.4% and +2.4%. `rsx-fifo` is now ~90% busy, so it is close to being the next limit. |

### Verified Milestone State (ACV `BLUS30516` `01.03`)

Cold boot -> Logos -> Autosave -> `NewGameLoad` -> Welcome -> Setup -> Emblem ->
Pilot Name OSK (`Raven`) -> Opening Movie (`acv_opening.pam`) -> `Ac4SortieScene`
(3,500+ DCX jobs, 23 AC paint bakes, `m0299`/`m0100`, 60+ 3D objects, `e5020`,
`o1663`) -> **Full 3D Prologue Intro Cutscene (`m0299`, 30–31 FPS)** -> **Basic
Movement Tutorial (dismissable)** -> **Live Playable 3D Prologue (`m0299` city
street, textured & lit player Armored Core, semi-truck, billboards, 3D `Route`
waypoint HUD, locked 30–31 FPS)** with **full live SDL2 audio (BGM, radio voice,
SFX)** on Vulkan (`PS3RECOMP_VK_GUEST_PROGRAMS=1`, `VK_DRAW_BATCH=1`, async
Wayland present), visually verified with `0` panics, `0` halts, `0` SPURS job
misses, and `0` RSX FIFO resyncs.

---

## ACVD Bring-Up & Parity (`BLUS31194` Update `01.02`)

*Armored Core: Verdict Day* (`BLUS31194` Update `01.02`, PS3 SDK 4.20) recompiled
(127,338 PPU functions across 65 chunks + **54 lifted SPU images**: 4 standalone
SPU ELFs + 21 relocatable PIC overlays including optional local `flashMP3.pic` +
29 `JOBCRT Ver14` SPURS jobs) and brought up end-to-end into live 3D gameplay on
Vulkan with full live SDL2 audio (`SPU_INTERP_UNLIFTED=0`).

### ACVD-Specific Fixes

1. **`JOBCRT Ver14` & `+0x60` Job Fingerprints (`scripts/lift_spu_jobs.py`, `engine/tools/spu_lifter.py`, `engine/runtime/spu/spurs_job.c`)**:
   - PS3 SDK 4.20 bumps embedded SPURS job CRT headers from `JOBCRT Ver13` to
     `JOBCRT Ver14` (29 binaries in ACVD `EBOOT.elf`, including Edge Geometry
     `spujob_01` at `0x01B8CC00`, 44,208 B) and dispatches several jobs (e.g.
     `spujob_18` at `0x01C07180` and `spujob_19` at `0x01C0C200`) with
     `sizeBinary = payload_size + 0x60` instead of `+ 0x50`. Generalized header
     detection to `JOBCRT Ver1[0-9]` across the lifter, `spurs_job.c` (`jm_iface`
     + `.rodata` reuse), and `lift_spu_jobs.py`, and registered `fp50`/`fp40`/`fp60`
     fingerprints in `games/acvd/spu/jobmods_register.c` (`0` SPURS job misses).
2. **`cellSaveDataAutoLoad2` `OK_LAST` vs `ERR_NODATA` (`engine/libs/system/cellSaveData.c`, `port/common/venide_hle.cpp`)**:
   - On first boot, ACVD's existence check (`func_0166BB40`) returns
     `CELL_SAVEDATA_CBRESULT_OK_LAST (1)` when `isNewData = 1` (unlike Options
     load, which returns `ERR_NODATA (-4)`). Previously
     `hle_venide_cellSaveDataAutoLoad2` converted any `!has_save && rc == 0` into
     `CELL_SAVEDATA_ERROR_CBRESULT (0x8002B401)`, hanging ACVD on a black screen.
     Exporting `g_cellSaveData_last_stat_cb_result` from `cellSaveData.c` and
     gating the `0x8002B401` conversion on `g_cellSaveData_last_stat_cb_result < 0`
     preserves both ACV/ACVD Options `NODATA` handling and ACVD's boot check.
3. **GPU-Rendered Linear Cubemap Coherence & Mip Pitch (`engine/libs/video/rsx_draw_engine.c`, `engine/libs/video/rsx_texture_layout.c`)**:
   - ACVD's AC armor shaders (`pipe226`/`pipe228`) sample an RGBM-encoded
     `32x32` linear environment cubemap (`t8 0:0x02610000`, `fA5`, 3 mips,
     `6 * 0x1C00 = 0xA800` bytes) generated from an FP16 cubemap
     (`0:0x0261A800`, `fmt 10`, `6 * 0x3800 = 0x15000` bytes) rendered
     face-by-face and mip-by-mip into individual 2D RSX render targets, then
     decode RGBM via `rgb / alpha`. Two engine bugs left `t8` all-zero
     (`0 / 0 = NaN` -> pure `(0, 0, 0)` black AC armor):
     - `rsx_texture_mip_chain()` passed `pitch = 0` for mip levels `> 0` instead
       of keeping the RSX linear row pitch across every mip level (producing
       face stride `0x2A00` instead of `0x3800` for `0:0x0261A800`).
     - `rsx_draw_engine.c` did not support `R16G16B16A16F` (`bpp = 8`) in
       `eng_surface_to_guest()`, did not flush small (`<= 256x256`) dirty VRAM
       surfaces on 64-slot surface-pool eviction, and did not flush dirty 2D
       surfaces spanning `[t.offset, t.offset + cspan)` when sampling a cubemap.
     - Fixing both restores full metallic/painted AC armor shading, specular
       highlights, and IBL reflections.
4. **Native Mouse Camera & Arbitrary FPS Hooks (`port/acvd/acvd_hooks.cpp`)**:
   - Full `BLUS31194` `01.02` parity with `acv_hooks.cpp`: native mouse camera
     (`AcPadOperator::Update` `0x00A85D38`, `CreateAcMoveController` `0x00ADE140`,
     `CreateAcCameraAngleCtrl` `0x00ADE3F4`, `AcMoveController::Update`
     `0x00A9227C`, `AcCameraAngleCtrl::Update` `0x00B488C8` with pitch axis at
     `+0x04`, `SnipeCameraAngleCtrl::Update` `0x00C5AE10`) plus arbitrary FPS
     unlock & decoupling (`DLDefaultFlipController_Ps3Gcm` vtable `0x01CFEDF8`
     forced mode `5` + steady-clock hybrid `WaitVBlank` pacer, `WorldImpl::Update`
     `0x00A62440` `dt` clamp, and `func_01103B00` 5-frame grace window via direct
     cross-TOC call to `func_00281F08`). Shared GCC 4.20 `.sdata2` TOC constants
     are intentionally left untouched.

### Verified Milestone State (ACVD `BLUS31194` `01.02`)

Cold boot -> PSN Notice / Offline flow -> 3D background (`o4173`) -> ACV save
import/new-data setup -> Welcome -> Setup -> Emblem (`PAINT2014`) -> Pilot Name
OSK (`Raven`) -> Save creation (`DESIGN`/`CUSMAP`/`UNAC`/`SSIMAGE`/`VSLOG`) ->
Basic Controls Tutorial (`m3300` highway mission) -> **Live Playable 3D Gameplay
(`m3300`, fully shaded & painted player Armored Core with metallic specular
highlights, buildings, highway overpass/signs, vehicles, reticle & `Route` HUD)**
at **locked 60.0 FPS** (`VENIDE_FPS_LIMIT=60`, `WorldImpl::Update 60.0 Hz`,
`sim_time = 5.00–5.02 s` per `5.0 s` wall clock, `~660K–681K` Edge Geometry jobs
/ 5 s at **26–29 us/job**) with **live SDL2 audio (`0.31–0.57` peaks,
`SPU_INTERP_UNLIFTED=0`)**, `0` panics, `0` halts, `0` SPURS job misses, and `0`
RSX FIFO resyncs.
