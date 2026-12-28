// What is different in this game for the code in ../../common/src. The addresses are those of Title Update 1.

#pragma once

#include <cstdint>

namespace game {

constexpr int kIndex = 1;  // In affogato::kGames.
constexpr char kUpdate[] = "Title Update 1";
// The disc that the update and the addresses fit.
constexpr char kDisc[] = "World (En, Fr, De, Es, It)";
constexpr uint32_t kTitleId = 0x4E4D0864, kMediaId = 0x1307F51A;
// The languages on the disc, for kernel.user_language.
struct Language {
  const char* name;
  const char* id;
};
constexpr Language kLanguages[] = {
    {"English", "1"}, {"German", "3"}, {"French", "4"}, {"Spanish", "5"}, {"Italian", "6"}};

// UpdateAc: where an AC keeps what works it, and the two classes of that which read a controller.
constexpr uint32_t kAcWorker = 588;
constexpr uint32_t kPlayerWorkers[] = {0x8208FAB0, 0x8208F8C0};
// UpdateViewAngle: the fields of the view that turn it up and down.
constexpr uint32_t kPitch = 92, kPitchSpeed = 96, kPitchReturns = 120, kPitchHighest = 168, kPitchLowest = 172;

// Where calls return to. PlaceOnScreen for the two lens flares, which turn the place back into one in
// the 3D view. DrawImage for movies that fill the screen. DrawVertices for the opening cinematic.
constexpr uint32_t kFlares[] = {0x82CA7148, 0x82C9E134};
constexpr uint32_t kMovies[] = {0x82682310, 0x823A24D8};
constexpr uint32_t kOpening = 0x82BC6DDC;

}  // namespace game
