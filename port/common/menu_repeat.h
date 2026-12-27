#pragma once
/*
 * Menu key repeat at any frame rate (ACV & ACVD).
 *
 * AppPad::Update counts frames while a button is held: a press loads the delay
 * count, and each time the count runs out the button fires again and loads the
 * interval count. Above the frame rate the game asked for, menus scroll too fast.
 * This gives the counts that last as long as the game's own do at its own rate.
 */
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>

class MenuRepeat {
public:
    using clock = std::chrono::steady_clock;

    /* Call once per frame. */
    void tick(clock::time_point now)
    {
        if (last_ != clock::time_point{}) {
            const double dt = std::clamp(std::chrono::duration<double>(now - last_).count(), 1e-4, 0.1);
            /* Bounded steps: one long frame (a part loading) must not speed the repeat up. */
            frame_s_ += 0.1 * (std::clamp(dt, 0.5 * frame_s_, 1.5 * frame_s_) - frame_s_);
        }
        last_ = now;
    }

    /* A count of n fires on frame n + 1. vblanks: how many the game holds a frame for (1 = 60 fps, 2 = 30). */
    uint32_t frames(uint32_t count, uint32_t vblanks) const
    {
        const long n = std::lround((count + 1) * vblanks / 60.0 / frame_s_);
        return static_cast<uint32_t>(std::max(n, 1L) - 1);
    }

private:
    clock::time_point last_{};
    double            frame_s_ = 1.0 / 60.0;
};
