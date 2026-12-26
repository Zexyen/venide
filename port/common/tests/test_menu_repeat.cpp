/*
 * Holds a button at several frame rates and checks the menu repeats at the PS3's pace:
 *   c++ -std=c++20 port/common/tests/test_menu_repeat.cpp -o /tmp/test_menu_repeat && /tmp/test_menu_repeat
 */
#undef NDEBUG
#include "../menu_repeat.h"

#include <cassert>
#include <cstdio>

using namespace std::chrono;

static MenuRepeat run(double fps, int n)
{
    MenuRepeat r;
    MenuRepeat::clock::time_point t{seconds(1)};
    for (int i = 0; i < n; i++) r.tick(t += nanoseconds(static_cast<long long>(1e9 / fps)));
    return r;
}

int main()
{
    /* At the game's own rate its counts are left as they are. */
    assert(run(60, 500).frames(15, 1) == 15 && run(60, 500).frames(5, 1) == 5);
    assert(run(30, 500).frames(15, 2) == 15 && run(30, 500).frames(5, 2) == 5);

    for (double fps : {30.0, 60.0, 90.0, 120.0, 144.0, 165.0, 240.0, 1000.0})
        for (uint32_t vblanks : {1u, 2u}) {
            const MenuRepeat r = run(fps, 500);
            const double interval = (r.frames(5, vblanks) + 1) / fps, delay = (r.frames(15, vblanks) + 1) / fps;
            assert(std::abs(interval - 0.1 * vblanks) <= 0.51 / fps);
            assert(std::abs(delay - 16 / 60.0 * vblanks) <= 0.51 / fps);
        }

    /* A 100 ms hitch at 165 fps hardly moves the interval. */
    MenuRepeat r;
    MenuRepeat::clock::time_point t{seconds(1)};
    for (int i = 0; i < 500; i++) r.tick(t += microseconds(6061));
    r.tick(t += milliseconds(100));
    assert(r.frames(5, 1) >= 14);

    /* Frames slower than the repeat itself still repeat. */
    assert(run(5, 500).frames(5, 1) == 0);
    std::puts("menu repeat: ok");
}
