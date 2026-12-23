/*
 * Venide shared PS3 game runner.
 *
 * Compiled once per game target (venide-acv, venide-acvd) against that title's
 * generated ppu_recomp.h, and parameterized by venide_game_info().
 * Derived from engine/templates/project/main.cpp so upstream ps3recomp
 * updates stay easy to track.
 */
#include "ppu_recomp.h"
#include "win32_compat.h"

#include "port_extension.h"
#include "venide_game_info.h"
#include "venide_hle.h"
#include "venide_input.h"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef _WIN32
#include "guest_arena.h"
#endif

#if defined(__APPLE__)
#include <CoreFoundation/CoreFoundation.h>
#include <pthread.h>
#endif

#ifdef _WIN32
#include <timeapi.h>
#endif

/* ---------------------------------------------------------------------------
 * ps3recomp PPU scaffold symbols
 * -----------------------------------------------------------------------*/
extern "C" {
uint32_t ppu_load_elf(const char* path);
void     ppu_recomp_register(void);
void     ppu_hle_init(void);
void     ppu_sysprx_register(void);
void     ppu_fs_register(void);
void     lv2_init_syscalls(void);
void     cellGame_init_from_paramsfo(const char* sfo_path);
int      ppu_run(uint32_t entry_opd, uint32_t stack_top);

extern const char* ppu_vfs_root;
void     ps3_host_quit(const char* why);

extern uint32_t g_ppu_main_stack_addr;
extern uint32_t g_ppu_main_stack_size;

extern int     g_sys_process_exit_called;
extern int32_t g_sys_process_exit_code;

uint8_t* vm_base = nullptr;
extern uint32_t ppu_vm_size;

typedef void (*ps3_guest_caller_fn)(uint32_t, uint64_t, uint64_t, uint64_t, uint64_t,
                                    uint64_t, uint64_t, uint64_t, uint64_t);
extern ps3_guest_caller_fn g_ps3_guest_caller;
uint64_t ppu_guest_call(uint32_t, uint64_t, uint64_t, uint64_t, uint64_t,
                        uint64_t, uint64_t, uint64_t, uint64_t);

void     cellGcmTickVBlank(void);
void     cellGcmTickFlip(void);
uint64_t cellGcmGetFlipPeriodNs(void);
int      cellGcm_take_flip_pending(void);
void     cellGcm_rsx_process_fifo(void);
void     cellGcm_fifo_kick_wait(unsigned ms);
unsigned cellGcm_flip_request_count(void);
void     venide_jq_get_perf(uint64_t* jobs_out, uint64_t* us_out);
void     venide_jq_get_qstats(uint64_t* qsum, uint64_t* qmax, uint64_t* ifsum);
}

/* ---------------------------------------------------------------------------
 * RSX present backend selection
 * -----------------------------------------------------------------------*/
/* (a Windows build with PS3RECOMP_RSX_VULKAN takes Vulkan, as the release does) */
#if defined(_WIN32) && !defined(PS3RECOMP_RSX_VULKAN)
extern "C" int  rsx_d3d12_backend_init(uint32_t w, uint32_t h, const char* title);
extern "C" void rsx_d3d12_backend_present(void);
extern "C" int  rsx_d3d12_backend_pump_messages(void);
#  define rsx_backend_init    rsx_d3d12_backend_init
#  define rsx_backend_present rsx_d3d12_backend_present
#  define rsx_backend_pump    rsx_d3d12_backend_pump_messages
#  define RSX_BACKEND_NAME    "D3D12"
#elif defined(__APPLE__)
extern "C" int  rsx_metal_backend_init(uint32_t w, uint32_t h, const char* title);
extern "C" void rsx_metal_backend_present(void);
extern "C" int  rsx_metal_backend_pump_messages(void);
#  define rsx_backend_init    rsx_metal_backend_init
#  define rsx_backend_present rsx_metal_backend_present
#  define rsx_backend_pump    rsx_metal_backend_pump_messages
#  define RSX_BACKEND_NAME    "Metal"
#elif defined(PS3RECOMP_RSX_VULKAN)
extern "C" int  rsx_vulkan_backend_init(uint32_t w, uint32_t h, const char* title);
extern "C" void rsx_vulkan_backend_present(void);
extern "C" int  rsx_vulkan_backend_pump_messages(void);
#  define rsx_backend_init    rsx_vulkan_backend_init
#  define rsx_backend_present rsx_vulkan_backend_present
#  define rsx_backend_pump    rsx_vulkan_backend_pump_messages
#  define RSX_BACKEND_NAME    "Vulkan"
#else
extern "C" int  rsx_null_backend_init(uint32_t w, uint32_t h, const char* title);
extern "C" void rsx_null_backend_present(void);
extern "C" int  rsx_null_backend_pump_messages(void);
#  define rsx_backend_init    rsx_null_backend_init
#  define rsx_backend_present rsx_null_backend_present
#  define rsx_backend_pump    rsx_null_backend_pump_messages
#  define RSX_BACKEND_NAME    "null (headless software)"
#endif

#define VM_SIZE       0x100010000ull
#define STACK_TOP     0x0FF00000u
#define STACK_SIZE    0x00100000u
#define WINDOW_WIDTH  1280
#define WINDOW_HEIGHT 720

/* ---------------------------------------------------------------------------
 * Frame clock
 * -----------------------------------------------------------------------*/
static volatile LONG g_frames_presented = 0;
static std::mutex              g_rsx_ready_mu;
static std::condition_variable g_rsx_ready_cv;
static bool                    g_rsx_ready = false;

extern "C" unsigned ppu_boot_frames_presented(void)
{
    return (unsigned)g_frames_presented;
}

static void present_guest_frame(void)
{
    rsx_backend_present();
    InterlockedIncrement(&g_frames_presented);
}

static uint32_t venide_env_dim(const char* name, uint32_t fallback, uint32_t min_v, uint32_t max_v)
{
    const char* s = getenv(name);
    if (!s || !*s) return fallback;
    long v = strtol(s, nullptr, 10);
    if (v < (long)min_v || v > (long)max_v) return fallback;
    return (uint32_t)v;
}

static DWORD WINAPI frame_clock(LPVOID)
{
#ifdef __linux__
    pthread_setname_np(pthread_self(), "rsx-fifo");
#endif
    const VenideGameInfo* game = venide_game_info();
    const char* title = getenv("PS3_TITLE");
    if (!title || !*title) title = (game && game->title) ? game->title : "Venide";

    uint32_t win_w = venide_env_dim("VENIDE_WINDOW_WIDTH",  WINDOW_WIDTH,  640, 7680);
    uint32_t win_h = venide_env_dim("VENIDE_WINDOW_HEIGHT", WINDOW_HEIGHT, 360, 4320);
    int rsx_ok = (rsx_backend_init(win_w, win_h, title) == 0);
    fprintf(stderr, "[rsx] %s backend init (%ux%u) %s\n", RSX_BACKEND_NAME, win_w, win_h,
            rsx_ok ? "OK -- window open" : "FAILED");
    if (rsx_ok) {
        venide_input_attach_window(title);
    }
    {
        std::lock_guard<std::mutex> lk(g_rsx_ready_mu);
        g_rsx_ready = true;
    }
    g_rsx_ready_cv.notify_all();

    unsigned last_flip = 0;
    const auto vblank_origin = std::chrono::steady_clock::now();
    uint64_t vblank_idx = 0;
    auto next_vblank_ns = [&]() -> uint64_t {
        /* Exact rational 60.000 Hz VBlank schedule (zero long-term drift,
         * fixing the old 16 ms / 62.5 Hz GetTickCount64() quantization). */
        return (vblank_idx * 1000000000ULL) / 60ULL;
    };
    const bool perf_on = []() {
        const char* e = getenv("VENIDE_PERF");
        return e && *e && *e != '0';
    }();
    auto perf_t0 = std::chrono::steady_clock::now();
    uint64_t perf_wait_us = 0, perf_fifo_us = 0, perf_pres_us = 0;
    unsigned perf_frames0 = 0;
    uint64_t perf_jq0 = 0, perf_jqus0 = 0;

    for (;;) {
        const uint64_t flip_period_ns = cellGcmGetFlipPeriodNs();
        const uint32_t wait_cap_ms = (flip_period_ns == 0 || flip_period_ns < 10000000ULL) ? 1u : 4u;
        auto w0 = perf_on ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};
        cellGcm_fifo_kick_wait(wait_cap_ms);
        if (perf_on) {
            perf_wait_us += (uint64_t)std::chrono::duration_cast<std::chrono::microseconds>(
                std::chrono::steady_clock::now() - w0).count();
        }
        const uint64_t now_ns = (uint64_t)std::chrono::duration_cast<std::chrono::nanoseconds>(
            std::chrono::steady_clock::now() - vblank_origin).count();

        int fired = 0;
        while (now_ns >= next_vblank_ns() && fired < 240) {
            cellGcmTickVBlank();
            cellGcmTickFlip();
            if (rsx_ok && cellGcm_take_flip_pending()) {
                auto p0 = perf_on ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};
                present_guest_frame();
                if (perf_on) {
                    perf_pres_us += (uint64_t)std::chrono::duration_cast<std::chrono::microseconds>(
                        std::chrono::steady_clock::now() - p0).count();
                }
                last_flip = cellGcm_flip_request_count();
            }
            if (rsx_ok) {
                auto f0 = perf_on ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};
                cellGcm_rsx_process_fifo();
                if (perf_on) {
                    perf_fifo_us += (uint64_t)std::chrono::duration_cast<std::chrono::microseconds>(
                        std::chrono::steady_clock::now() - f0).count();
                }
            }
            vblank_idx++;
            fired++;
        }
        if (fired >= 240) {
            vblank_idx = (now_ns * 60ULL) / 1000000000ULL + 1ULL;
        }
        if (auto poll = port_extension()->frame_poll) poll();

        if (rsx_ok) {
            {
                auto f0 = perf_on ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};
                cellGcm_rsx_process_fifo();
                if (perf_on) {
                    perf_fifo_us += (uint64_t)std::chrono::duration_cast<std::chrono::microseconds>(
                        std::chrono::steady_clock::now() - f0).count();
                }
            }
            /* Poll adaptive flip completion outside the 60 Hz VBlank loop so
             * arbitrary frame rates (>60 FPS or uncapped) complete immediately
             * once the frame period elapses. */
            cellGcmTickFlip();

            if (rsx_backend_pump() != 0) {
                rsx_ok = 0;
                ps3_host_quit("window closed");
                continue;
            }
            venide_input_frame_tick();
            const int fp = cellGcm_take_flip_pending();
            const unsigned fc = cellGcm_flip_request_count();
            if (fp || fc != last_flip) {
                auto p0 = perf_on ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};
                present_guest_frame();
                if (perf_on) {
                    perf_pres_us += (uint64_t)std::chrono::duration_cast<std::chrono::microseconds>(
                        std::chrono::steady_clock::now() - p0).count();
                }
                last_flip = fc;
            } else if (fc == 0) {
                rsx_backend_present();
            }
        }

        if (perf_on) {
            auto tnow = std::chrono::steady_clock::now();
            double elapsed_s = std::chrono::duration<double>(tnow - perf_t0).count();
            if (elapsed_s >= 5.0) {
                unsigned cur_f = (unsigned)g_frames_presented;
                unsigned df = cur_f - perf_frames0;
                uint64_t jq_n = 0, jq_us = 0;
                venide_jq_get_perf(&jq_n, &jq_us);
                uint64_t djq = jq_n - perf_jq0;
                uint64_t djqus = jq_us - perf_jqus0;
                uint64_t qsum = 0, qmax = 0, ifsum = 0;
                venide_jq_get_qstats(&qsum, &qmax, &ifsum);
                fprintf(stderr,
                    "[venide/perf] %.1fs: frames=%u (%.1f fps) | fifo=%.0fms present=%.0fms wait=%.0fms | jq=%llu jobs (%.0f us/job, sum=%.0fms, avg_q=%.1f max_q=%llu avg_conc=%.2f)\n",
                    elapsed_s, df, df / elapsed_s,
                    perf_fifo_us * 1e-3, perf_pres_us * 1e-3, perf_wait_us * 1e-3,
                    (unsigned long long)djq,
                    djq ? (double)djqus / (double)djq : 0.0,
                    djqus * 1e-3,
                    djq ? (double)qsum / (double)djq : 0.0,
                    (unsigned long long)qmax,
                    djq ? (double)ifsum / (double)djq : 0.0);
                perf_t0 = tnow;
                perf_frames0 = cur_f;
                perf_wait_us = perf_fifo_us = perf_pres_us = 0;
                perf_jq0 = jq_n;
                perf_jqus0 = jq_us;
            }
        }
    }
    return 0;
}

/* ---------------------------------------------------------------------------
 * VFS root
 * -----------------------------------------------------------------------*/
static char s_vfs_root[1024];

static void derive_vfs_root(const char* eboot)
{
    const char* env = getenv("PS3_VFS_ROOT");
    if (env && *env) { ppu_vfs_root = env; return; }

    strncpy(s_vfs_root, eboot, sizeof s_vfs_root - 1);
    for (char* p = s_vfs_root; *p; p++) if (*p == '\\') *p = '/';
    for (int i = 0; i < 3; i++) { char* s = strrchr(s_vfs_root, '/'); if (s) *s = 0; }
    if (!s_vfs_root[0]) strcpy(s_vfs_root, ".");
    ppu_vfs_root = s_vfs_root;
}

/* ---------------------------------------------------------------------------
 * Guest VM allocation
 * -----------------------------------------------------------------------*/
#ifdef _WIN32
static LONG WINAPI vm_commit_veh(EXCEPTION_POINTERS* ep)
{
    if (ep->ExceptionRecord->ExceptionCode == EXCEPTION_ACCESS_VIOLATION) {
        ULONG_PTR fault = ep->ExceptionRecord->ExceptionInformation[1];
        uintptr_t base  = (uintptr_t)vm_base;
        if (vm_base && fault >= base && fault < base + VM_SIZE) {
            void* page = (void*)(fault & ~(uintptr_t)0xFFFF);
            if (VirtualAlloc(page, 0x10000, MEM_COMMIT, PAGE_READWRITE))
                return EXCEPTION_CONTINUE_EXECUTION;
        }
    }
    return EXCEPTION_CONTINUE_SEARCH;
}
#endif

static bool alloc_guest_vm(void)
{
#ifdef _WIN32
    AddVectoredExceptionHandler(1, vm_commit_veh);
    vm_base = (uint8_t*)VirtualAlloc(NULL, VM_SIZE, MEM_RESERVE, PAGE_READWRITE);
    ppu_vm_size = 0;
#else
    vm_base = guest_arena_map(VM_SIZE);
    ppu_vm_size = 0;
    if (vm_base && ((uintptr_t)vm_base & 0xFFFFFFFFu)) {
        fprintf(stderr, "guest arena at %p is not 4 GB aligned\n", (void*)vm_base);
        guest_arena_unmap(vm_base, VM_SIZE);
        vm_base = nullptr;
    }
#endif
    return vm_base != nullptr;
}

static void harness_guest_caller(uint32_t opd, uint64_t a0, uint64_t a1,
                                 uint64_t a2, uint64_t a3, uint64_t a4,
                                 uint64_t a5, uint64_t a6, uint64_t a7)
{
    ppu_guest_call(opd, a0, a1, a2, a3, a4, a5, a6, a7);
}

#if defined(__APPLE__)
struct guest_run { uint32_t entry, stack_top; int rc; volatile int done; };

static void* guest_thread(void* arg)
{
    guest_run* g = (guest_run*)arg;
    g->rc = ppu_run(g->entry, g->stack_top);
    __atomic_store_n(&g->done, 1, __ATOMIC_RELEASE);
    CFRunLoopStop(CFRunLoopGetMain());
    return nullptr;
}

static int run_guest(uint32_t entry, uint32_t stack_top)
{
    static guest_run g;
    g.entry = entry; g.stack_top = stack_top; g.rc = 0; g.done = 0;
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setstacksize(&attr, 256u * 1024u * 1024u);
    pthread_t th;
    int err = pthread_create(&th, &attr, guest_thread, &g);
    pthread_attr_destroy(&attr);
    if (err != 0) {
        fprintf(stderr, "[boot] could not start the guest thread (%d)\n", err);
        return -1;
    }
    while (!__atomic_load_n(&g.done, __ATOMIC_ACQUIRE))
        CFRunLoopRunInMode(kCFRunLoopDefaultMode, 0.05, false);
    pthread_join(th, nullptr);
    return g.rc;
}
#else
static int run_guest(uint32_t entry, uint32_t stack_top) { return ppu_run(entry, stack_top); }
#endif

static void port_extension_stop_once(void)
{
    static std::atomic<bool> stopped{false};
    if (stopped.exchange(true)) return;
    if (auto stop = port_extension()->stop) stop();
}

static void venide_set_default_env(const char* name, const char* value)
{
#ifdef _WIN32
    if (!getenv(name)) _putenv_s(name, value);
#else
    setenv(name, value, 0);
#endif
}

static void venide_detect_dev_flash(void)
{
    const char* cur = getenv("PS3_DEV_FLASH");
    if (cur && *cur) return;

    const char* candidates[3] = { nullptr, nullptr, nullptr };
    char buf0[1024], buf1[1024];
    int n = 0;

    if (const char* hdd0 = getenv("PS3_HDD0_ROOT"); hdd0 && *hdd0) {
        snprintf(buf0, sizeof buf0, "%s/../dev_flash", hdd0);
        candidates[n++] = buf0;
    }
    if (const char* home = getenv("HOME"); home && *home) {
        snprintf(buf1, sizeof buf1, "%s/.config/rpcs3/dev_flash", home);
        candidates[n++] = buf1;
    }

    for (int i = 0; i < n; i++) {
        char probe[1280];
        snprintf(probe, sizeof probe, "%s/sys/external/flashMP3.pic", candidates[i]);
        if (FILE* f = fopen(probe, "rb")) {
            fclose(f);
            venide_set_default_env("PS3_DEV_FLASH", candidates[i]);
            return;
        }
    }
}

int main(int argc, char** argv)
{
    const VenideGameInfo* game = venide_game_info();

    if (argc < 2) {
        printf("usage: %s <decrypted EBOOT.elf>\n", argv[0]);
        printf("  title: %s (%s)\n", game->title, game->title_id);
        return 2;
    }

    /* Dantelion2 defaults (all overridable via environment):
     * - SPU DMA over GCM put wakes the RSX FIFO walker immediately
     * - 32 KiB segmented ring keeps cellGcmSys's auto-recycler off the SPU ring
     * - Guest RSX shader translation + batched draws + direct async present
     * - Embedded FMOD DSPs and local flashMP3.pic are natively lifted when available;
     *   keep SPU_INTERP_UNLIFTED=1 as a fallback if optional firmware PICs are absent
     * - Auto-detect dev_flash for flashMP3.pic so FMOD Ex audio initializes */
    venide_set_default_env("PS3RECOMP_GCM_SPU_PUT_KICK",          "1");
    venide_set_default_env("PS3RECOMP_GCM_PPU_PUT_KICK",          "1");
    venide_set_default_env("GCM_FIFO_SEGMENT",                    "0x8000");
    venide_set_default_env("PS3RECOMP_VK_GUEST_PROGRAMS",         "1");
    venide_set_default_env("PS3RECOMP_VK_WINDOW",                 "1");
    venide_set_default_env("VK_DRAW_BATCH",                       "1");
    venide_set_default_env("PS3RECOMP_VK_DIRECT_PRESENT",         "1");
    venide_set_default_env("PS3RECOMP_RSX_PRESENT_THREAD",        "1");
    venide_set_default_env("PS3RECOMP_RSX_PRESENT_THREAD_DEPTH",  "2");
    venide_set_default_env("SPU_INTERP_UNLIFTED",                 "1");
    venide_set_default_env("SPU_FLOAT_RZ",                        "1");
    venide_set_default_env("SPU_MFC_LOOKUP_CACHE",                "1");
    venide_set_default_env("PS3RECOMP_SPU_LIVE_HOLDERS",          "1");
    venide_set_default_env("PS3RECOMP_SPU_NOOP_COMMIT",           "1");
    venide_set_default_env("PS3RECOMP_SPU_LIVE_STATS",            "0");
    venide_set_default_env("PS3RECOMP_SPURS_WORKER_WAKE",         "1");
    /* Its jobs report through event flags; the queues wait for the graphics SPUs */
    venide_set_default_env("PS3RECOMP_SPURS_JOB_EVENTS",          "0");
    venide_set_default_env("PS3RECOMP_PPU_RESV_OPEN_COUNT",       "1");
    venide_set_default_env("PS3RECOMP_USLEEP_SPIN_US",            "64");
    venide_set_default_env("PS3RECOMP_GCM_FLIP_PACING",           "adaptive");
    venide_set_default_env("PS3_VERBOSE",                         "0");
    venide_set_default_env("GCM_HANDLER_THREAD",                  "1");
    /* Frame-rate limit & VSync wiring:
     * VENIDE_FPS_LIMIT = native | 30 | 60 | 90 | 120 | 144 | 165 | 240 | <N> | unlimited (0)
     * VENIDE_VSYNC     = on (fifo) | mailbox | off (immediate) | adaptive (fifo_relaxed)
     * When running above 60 FPS or uncapped with VENIDE_VSYNC unset, prefer
     * MAILBOX on Vulkan (tear-free, unthrottled) and D3D12_VSYNC=0 on D3D12 so
     * a 60 Hz monitor does not silently clamp the unlocked frame rate. */
    {
        const char* vs_env = getenv("VENIDE_VSYNC");
        if (vs_env && *vs_env) {
            if (!strcmp(vs_env, "off") || !strcmp(vs_env, "0") || !strcmp(vs_env, "immediate")) {
                venide_set_default_env("PS3RECOMP_VK_PRESENT_MODE", "immediate");
                venide_set_default_env("D3D12_VSYNC", "0");
            } else if (!strcmp(vs_env, "mailbox") || !strcmp(vs_env, "fast")) {
                venide_set_default_env("PS3RECOMP_VK_PRESENT_MODE", "mailbox");
                venide_set_default_env("D3D12_VSYNC", "0");
            } else if (!strcmp(vs_env, "adaptive") || !strcmp(vs_env, "fifo_relaxed")) {
                venide_set_default_env("PS3RECOMP_VK_PRESENT_MODE", "fifo_relaxed");
            } else {
                venide_set_default_env("PS3RECOMP_VK_PRESENT_MODE", "fifo");
            }
        }
        const char* fps_env = getenv("VENIDE_FPS_LIMIT");
        if (fps_env && *fps_env) {
            if (!strcmp(fps_env, "unlimited") || !strcmp(fps_env, "uncapped") || !strcmp(fps_env, "0")) {
                venide_set_default_env("PS3RECOMP_FPS_LIMIT", "0");
                venide_set_default_env("PS3RECOMP_VK_PRESENT_MODE", "mailbox");
                venide_set_default_env("D3D12_VSYNC", "0");
            } else if (strcmp(fps_env, "native") != 0 && strcmp(fps_env, "default") != 0) {
                char* end = nullptr;
                long v = strtol(fps_env, &end, 10);
                if (end && end != fps_env && v > 0 && v <= 10000) {
                    venide_set_default_env("PS3RECOMP_FPS_LIMIT", fps_env);
                    if (v > 60) {
                        venide_set_default_env("PS3RECOMP_VK_PRESENT_MODE", "mailbox");
                        venide_set_default_env("D3D12_VSYNC", "0");
                    }
                }
            }
        }
    }
    venide_detect_dev_flash();
    venide_input_init();

#ifdef _WIN32
#pragma comment(lib, "winmm.lib")
    timeBeginPeriod(1);
    setvbuf(stdout, NULL, _IONBF, 0);
#endif

    printf("=== Venide: %s (%s) ===\n", game->title, game->title_id);

    if (auto prepare = port_extension()->prepare) prepare(argv[1]);

    if (!alloc_guest_vm()) {
        fprintf(stderr, "ERROR: could not allocate the guest address space\n");
        return 1;
    }

    uint32_t entry = ppu_load_elf(argv[1]);
    if (!entry) {
        fprintf(stderr, "ERROR: could not load %s\n", argv[1]);
        return 1;
    }

    derive_vfs_root(argv[1]);
    printf("[boot] VFS root: %s\n", ppu_vfs_root);

    {
        char sfo[1280];
        snprintf(sfo, sizeof sfo, "%s/PS3_GAME/PARAM.SFO", ppu_vfs_root);
        FILE* sf = fopen(sfo, "rb");
        if (!sf) {
            snprintf(sfo, sizeof sfo, "%s/PARAM.SFO", ppu_vfs_root);
            sf = fopen(sfo, "rb");
        }
        if (sf) {
            fclose(sf);
            cellGame_init_from_paramsfo(sfo);
            printf("[boot] PARAM.SFO: %s\n", sfo);
        }
    }

    ppu_recomp_register();
    if (game->load_prx_modules) game->load_prx_modules();
    /* Register Venide shared + per-title ctx overrides BEFORE ppu_sysprx_register
     * because ps3recomp's ctx dispatch table is first-match-wins. */
    venide_hle_register_common();
    if (game->register_hooks) game->register_hooks();
    ppu_hle_init();
    ppu_sysprx_register();
    ppu_fs_register();
    lv2_init_syscalls();

    g_ps3_guest_caller = harness_guest_caller;
    if (auto start = port_extension()->start) start(argv[1]);
    if (port_extension()->stop) std::atexit(port_extension_stop_once);
    CreateThread(NULL, 4u * 1024 * 1024, frame_clock, NULL, 0, NULL);
    /* Wait until the RSX backend & draw engine finish initializing before
     * starting guest code, otherwise early _cellGcmInitBody / NV4097 setup
     * FIFO commands can run before rsx_draw_engine_init() is active. */
    {
        std::unique_lock<std::mutex> lk(g_rsx_ready_mu);
        g_rsx_ready_cv.wait(lk, [] { return g_rsx_ready; });
    }

    printf("\n[boot] dispatching entry OPD 0x%08X (stack top 0x%08X)\n\n",
           entry, STACK_TOP);

    g_ppu_main_stack_addr = STACK_TOP - STACK_SIZE;
    g_ppu_main_stack_size = STACK_SIZE;

    int rc = run_guest(entry, STACK_TOP);
    printf("\n[boot] ppu_run returned %d (entry function unwound)\n", rc);

    return g_sys_process_exit_called ? (int)g_sys_process_exit_code : 0;
}
