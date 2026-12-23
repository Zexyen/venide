/*
 * Decodes a whole .pam twice (a rewind must give the same pictures) and writes
 * the middle one to a .ppm to look at. Needs FFmpeg and a movie of the game:
 *   c++ -std=c++20 -DPS3RECOMP_FFMPEG_RUNTIME -I engine/include -I engine/libs/codec \
 *       port/common/tests/test_venide_movie.cpp port/common/venide_movie.cpp \
 *       -x c engine/libs/codec/vdec_ffmpeg.c engine/libs/codec/ffmpeg_runtime.c -o /tmp/test_movie \
 *       && /tmp/test_movie <USRDIR>/movie/jp/tu_move.pam /tmp/middle.ppm
 */
#include "../venide_movie.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

#include "ps3emu/ps3types.h"
extern "C" {
uint8_t* vm_base;
uint32_t ppu_vm_size;
void ps3_ww_report_inline(uint32_t, uint64_t, int) {}
uint32_t g_ww_lo, g_ww_hi;
int g_resv_store_active;
void ppu_resv_break_store(uint64_t) {}
void spu_lockline_lock(void) {}
void spu_lockline_unlock(void) {}
int spu_coh_is_reserved(uint32_t) { return 0; }
void spu_coh_notify_write(uint32_t) {}
void vdec_store_picture(u32 dst, const u8* yuv, u32 w, u32 h, u32 format, u32 matrix, u8 alpha);
}

static uint64_t run(VenideMovie* m, unsigned* count)
{
    VenideMoviePicture p;
    uint64_t hash = 1469598103934665603ull;
    for (*count = 0; venide_movie_next(m, &p); ++*count)
        for (uint32_t i = 0; i < p.width * p.height * 3 / 2; i += 7) hash = (hash ^ p.yuv[i]) * 1099511628211ull;
    return hash;
}

int main(int argc, char** argv)
{
    if (argc < 3) return 2;
    VenideMovie* m = venide_movie_open(argv[1]);
    if (!m) { puts("FAIL: not opened"); return 1; }
    unsigned a = 0, b = 0;
    const uint64_t first = run(m, &a);
    venide_movie_rewind(m);
    if (!a || run(m, &b) != first || a != b) { printf("FAIL: %u pictures, then %u\n", a, b); return 1; }

    venide_movie_rewind(m);
    VenideMoviePicture p{};
    for (unsigned i = 0; i <= a / 2; i++) venide_movie_next(m, &p);
    std::vector<uint8_t> guest(p.width * p.height * 4 + 64);
    vm_base = guest.data();
    ppu_vm_size = (uint32_t)guest.size();
    vdec_store_picture(0, p.yuv, p.width, p.height, 1, 1, 255);
    FILE* f = fopen(argv[2], "wb");
    fprintf(f, "P6 %u %u 255\n", p.width, p.height);
    for (uint32_t i = 0; i < p.width * p.height; i++) fwrite(&guest[i * 4], 1, 3, f);
    fclose(f);
    venide_movie_close(m);
    printf("PASS: %u pictures of %ux%u, %u ticks each, the same after a rewind\n", a, p.width, p.height, p.ticks);
}
