// SPDX-License-Identifier: GPL-3.0-or-later
// Pokémon Pokopia, dedicated server: its controller (pkp_server_pad.cpp). Button presses and stick pushes the server queues are added to
// player 1's pad by a filter of the hid service (nxrt/input_source.h) just before the game samples it, so they work in every build and with
// any input source (play mode's window or none). What a person holds on a real pad still reaches the game too.
#pragma once
#include <cstdint>

namespace nxrt::games::pkp::server_pad {

void start();   // adds the filter (once)
void stop();    // removes it and drops what is queued

// Queues a press: `buttons` (hid::btn bits) held for hold_ms, then nothing for gap_ms. Any thread.
void press(uint64_t buttons, int hold_ms = 120, int gap_ms = 300);
// Queues the left stick at (x, y), -1..1 with + right and up, for ms; released after.
void stick(float x, float y, int ms);
// Holds the left stick at (x, y) whenever nothing is queued, until it is held elsewhere; (0, 0) lets go.
void hold_stick(float x, float y);
bool idle();    // nothing queued or held
void clear();   // drops what is queued and lets go of what is held

}  // namespace nxrt::games::pkp::server_pad
