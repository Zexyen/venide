/*
 * The picture track of a PS3 movie (.pam: a 2 KiB-aligned PAMF header, then an
 * MPEG-2 program stream with MPEG-2 video), read from the host file and decoded
 * by the engine's vdec_ffmpeg. The LPCM audio some movies carry is not read.
 */
#pragma once

#include <cstdint>

struct VenideMovie;

struct VenideMoviePicture {
    const uint8_t* yuv;   /* I420 without padding, valid until the next call */
    uint32_t width, height;
    uint32_t ticks;       /* how long it is shown, 90 kHz */
};

/* nullptr when the file is not a movie or the build / machine has no decoder. */
VenideMovie* venide_movie_open(const char* host_path);
void venide_movie_close(VenideMovie* m);

/* The next picture in display order, false at the end of the movie. */
bool venide_movie_next(VenideMovie* m, VenideMoviePicture* out);

/* Start over from the first picture. */
void venide_movie_rewind(VenideMovie* m);
