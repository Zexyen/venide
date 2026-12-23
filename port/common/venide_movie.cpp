#include "venide_movie.h"

#include "cellVdec.h"
#include "vdec_ffmpeg.h"

#include <cstdio>
#include <cstdlib>
#include <deque>
#include <vector>

struct VenideMovie {
    FILE*                    file = nullptr;
    long                     data_start = 0;
    VdecFf*                  dec = nullptr;
    std::vector<uint8_t>     es;                 /* video bytes not decoded yet */
    size_t                   scanned = 0;        /* es before this holds no uncounted start code */
    bool                     has_picture = false;/* es starts with a whole picture header */
    bool                     ended = false;
    std::deque<VdecFfPicture> ready;
    uint8_t*                 shown = nullptr;    /* what the last next() returned */
};

static constexpr uint8_t kVideoStream = 0xE0;

/* Append the next video packet's payload to es; false at the end of the file. */
static bool read_packet(VenideMovie* m)
{
    for (;;) {
        uint8_t h[10];
        if (fread(h, 1, 4, m->file) != 4) return false;
        if (h[0] || h[1] || h[2] != 1) return false;
        if (h[3] == 0xB9) return false;                      /* program end */
        if (h[3] == 0xBA) {                                  /* pack header, then stuffing */
            if (fread(h, 1, 10, m->file) != 10) return false;
            if (fseek(m->file, h[9] & 7, SEEK_CUR)) return false;
            continue;
        }
        if (fread(h + 4, 1, 2, m->file) != 2) return false;
        const uint32_t len = (uint32_t)h[4] << 8 | h[5];
        if (h[3] != kVideoStream) {
            if (fseek(m->file, len, SEEK_CUR)) return false;
            continue;
        }
        const size_t at = m->es.size();
        m->es.resize(at + len);
        if (fread(m->es.data() + at, 1, len, m->file) != len) { m->es.resize(at); return false; }
        const size_t header = len >= 3 ? 3u + m->es[at + 2] : len;
        if (header > len) { m->es.resize(at); return false; }
        m->es.erase(m->es.begin() + (long)at, m->es.begin() + (long)(at + header));
        return true;
    }
}

static void on_picture(void* ctx, const VdecFfPicture* pic)
{
    static_cast<VenideMovie*>(ctx)->ready.push_back(*pic);
}

/* The size of the access unit at the front of es, 0 when it is not all there yet:
 * the next sequence, group or picture header after a picture starts another one. */
static size_t unit_size(VenideMovie* m)
{
    const std::vector<uint8_t>& es = m->es;
    size_t& i = m->scanned;
    for (; i + 4 <= es.size(); i++) {
        if (es[i] || es[i + 1] || es[i + 2] != 1) continue;
        const uint8_t code = es[i + 3];
        if (code != 0x00 && code != 0xB3 && code != 0xB8) continue;
        if (m->has_picture) return i;
        m->has_picture = code == 0x00;
    }
    return 0;
}

static void decode_front(VenideMovie* m, size_t size)
{
    vdec_ff_decode(m->dec, m->es.data(), (u32)size, 0, on_picture, m);
    m->es.erase(m->es.begin(), m->es.begin() + (long)size);
    m->scanned = 0;
    m->has_picture = false;
}

static void drop_pictures(VenideMovie* m)
{
    for (VdecFfPicture& p : m->ready) free(p.yuv);
    m->ready.clear();
    free(m->shown);
    m->shown = nullptr;
}

VenideMovie* venide_movie_open(const char* host_path)
{
    FILE* f = fopen(host_path, "rb");
    if (!f) return nullptr;
    uint8_t h[12];
    if (fread(h, 1, sizeof h, f) != sizeof h || h[0] != 'P' || h[1] != 'A' || h[2] != 'M' || h[3] != 'F') {
        fclose(f);
        return nullptr;
    }
    VdecFf* dec = vdec_ff_open(CELL_VDEC_CODEC_TYPE_MPEG2);
    if (!dec) { fclose(f); return nullptr; }
    VenideMovie* m = new VenideMovie;
    m->file = f;
    m->dec = dec;
    m->data_start = (long)(((uint32_t)h[8] << 24 | (uint32_t)h[9] << 16 | (uint32_t)h[10] << 8 | h[11]) * 2048u);
    venide_movie_rewind(m);
    return m;
}

void venide_movie_close(VenideMovie* m)
{
    if (!m) return;
    drop_pictures(m);
    vdec_ff_close(m->dec);
    fclose(m->file);
    delete m;
}

bool venide_movie_next(VenideMovie* m, VenideMoviePicture* out)
{
    while (m->ready.empty() && !m->ended) {
        if (size_t size = unit_size(m)) {
            decode_front(m, size);
        } else if (!read_packet(m)) {
            if (!m->es.empty()) decode_front(m, m->es.size());
            vdec_ff_drain(m->dec, on_picture, m);
            m->ended = true;
        }
    }
    if (m->ready.empty()) return false;
    const VdecFfPicture p = m->ready.front();
    m->ready.pop_front();
    free(m->shown);
    m->shown = p.yuv;
    *out = { p.yuv, p.width, p.height, p.frame_ticks ? p.frame_ticks : 3003u };
    return true;
}

void venide_movie_rewind(VenideMovie* m)
{
    drop_pictures(m);
    m->es.clear();
    m->scanned = 0;
    m->has_picture = false;
    m->ended = false;
    vdec_ff_reset(m->dec);
    fseek(m->file, m->data_start, SEEK_SET);
}
