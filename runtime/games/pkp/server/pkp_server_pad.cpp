// SPDX-License-Identifier: GPL-3.0-or-later
// Pokémon Pokopia, dedicated server: its controller (pkp_server_pad.h). A queue of timed steps; the hid service's sampling thread runs the
// filter about every 5 ms and adds the step due now to player 1's pad: the first connected of the player 1 pad and the handheld pad, or
// player 1 connected as a full controller when no pad is (a source with no pads at all, such as a server with no window).
#include "server/pkp_server_pad.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <deque>
#include <mutex>

#include "nxrt/input_source.h"

namespace nxrt::games::pkp::server_pad {
namespace {

using Clock = std::chrono::steady_clock;

struct Step {
    uint64_t buttons = 0;
    float lx = 0, ly = 0;
    int ms = 0;
};

struct Pad {
    std::mutex mu;
    std::deque<Step> steps;
    Clock::time_point started{};   // when the head step started (time_point{}: not yet)
    float hold_x = 0, hold_y = 0;  // the stick while nothing is queued (hold_stick)
    bool on = false;
};
Pad& pad() {
    static Pad p;
    return p;
}

int32_t axis(float v) { return static_cast<int32_t>(std::lround(std::clamp(v, -1.f, 1.f) * 32767.f)); }

void filter(hid::InputSnapshot& snap, void*) {
    Pad& p = pad();
    std::lock_guard<std::mutex> lk(p.mu);
    const Clock::time_point now = Clock::now();
    while (!p.steps.empty()) {
        if (p.started == Clock::time_point{}) p.started = now;
        if (now - p.started < std::chrono::milliseconds(p.steps.front().ms)) break;
        p.steps.pop_front();
        p.started = Clock::time_point{};
    }
    Step held{0, p.hold_x, p.hold_y, 0};
    if (p.steps.empty() && held.lx == 0 && held.ly == 0) return;
    const Step& s = p.steps.empty() ? held : p.steps.front();
    hid::NpadInput* n = nullptr;
    for (uint32_t slot : {0u, hid::kNpadSlotHandheld})
        if (!n && snap.npad[slot].connected) n = &snap.npad[slot];
    if (!n) {
        n = &snap.npad[0];
        n->connected = true;
        n->style = hid::NpadStyle::FullKey;
    }
    n->buttons |= s.buttons;
    if (s.lx != 0 || s.ly != 0) {
        n->left = {axis(s.lx), axis(s.ly)};
        n->buttons &= ~(hid::btn(hid::kBtnStickLLeft) | hid::btn(hid::kBtnStickLUp) | hid::btn(hid::kBtnStickLRight) | hid::btn(hid::kBtnStickLDown));
    }
}

void push(const Step& s) {
    Pad& p = pad();
    std::lock_guard<std::mutex> lk(p.mu);
    p.steps.push_back(s);
}

}  // namespace

void start() {
    Pad& p = pad();
    {
        std::lock_guard<std::mutex> lk(p.mu);
        if (p.on) return;
        p.on = true;
    }
    hid::add_input_filter(&filter, nullptr);
}

void stop() {
    hid::remove_input_filter(&filter, nullptr);
    clear();
    std::lock_guard<std::mutex> lk(pad().mu);
    pad().on = false;
}

void press(uint64_t buttons, int hold_ms, int gap_ms) {
    push({buttons, 0, 0, hold_ms});
    if (gap_ms > 0) push({0, 0, 0, gap_ms});
}

void stick(float x, float y, int ms) {
    push({0, x, y, ms});
    push({0, 0, 0, 100});
}

void hold_stick(float x, float y) {
    Pad& p = pad();
    std::lock_guard<std::mutex> lk(p.mu);
    p.hold_x = x;
    p.hold_y = y;
}

bool idle() {
    Pad& p = pad();
    std::lock_guard<std::mutex> lk(p.mu);
    return p.steps.empty();
}

void clear() {
    Pad& p = pad();
    std::lock_guard<std::mutex> lk(p.mu);
    p.steps.clear();
    p.started = Clock::time_point{};
    p.hold_x = p.hold_y = 0;
}

}  // namespace nxrt::games::pkp::server_pad
