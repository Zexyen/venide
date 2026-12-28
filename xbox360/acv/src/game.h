// What is different in this game for the code in ../../common/src. The addresses are those of Title Update 3.

#pragma once

#include <cstdint>

namespace game {

constexpr int kIndex = 0;  // In affogato::kGames.
constexpr char kUpdate[] = "Title Update 3";
// The disc that the update and the addresses fit.
constexpr char kDisc[] = "USA";
constexpr uint32_t kTitleId = 0x4E4D084F, kMediaId = 0x320FF4C0;
// The languages on the disc, for kernel.user_language.
struct Language {
  const char* name;
  const char* id;
};
constexpr Language kLanguages[] = {{"English", "1"}, {"French", "4"}, {"Spanish", "5"}};

// UpdateAc: where an AC keeps what works it, and the two classes of that which read a controller.
constexpr uint32_t kAcWorker = 456;
constexpr uint32_t kPlayerWorkers[] = {0x82091D2C, 0x82091B10};
// UpdateViewAngle: the fields of the view that turn it up and down.
constexpr uint32_t kPitch = 56, kPitchSpeed = 60, kPitchReturns = 84, kPitchHighest = 96, kPitchLowest = 100;

// Where calls return to. PlaceOnScreen for the two lens flares, which turn the place back into one in
// the 3D view. DrawImage for movies that fill the screen. DrawVertices for the opening cinematic.
constexpr uint32_t kFlares[] = {0x82559B1C, 0x8255FEA4};
constexpr uint32_t kMovies[] = {0x826372C0, 0x826C5260};
constexpr uint32_t kOpening = 0x822EAEF8;

}  // namespace game
