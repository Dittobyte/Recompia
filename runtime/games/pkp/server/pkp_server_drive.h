// SPDX-License-Identifier: GPL-3.0-or-later
// Pokémon Pokopia, dedicated server: the hosting driver (pkp_server_drive.cpp). A state machine that gets the game from start to a hosted
// Link Play session and back there after any drop, from what the game shows (the session byte, whether the world runs, whether one of its
// menus is up, the player's position) and the server's controller (pkp_server_pad.h). No guest calls: it presses what a player would.
#pragma once
#include <chrono>
#include <cstdint>

namespace nxrt::games::pkp::server_drive {

using Clock = std::chrono::steady_clock;

// What the game shows, sampled about ten times a second on the game thread.
struct Observed {
    bool world = false;        // the player is in the world and the game takes input (play mode's in_game and the follow camera)
    bool menu = false;         // one of the game's menus with a selection cursor is up over the world (the menu module's detection)
    uint8_t session = 0;       // GameMgr+0x90: bit 0 online, bit 1 host, bit 2 visitor
    uint8_t stage = 0;         // GameMgr+0x18
    bool have_pos = false;
    float x = 0, y = 0, z = 0, heading = 0;   // the local player's position (world units, Y up) and heading (radians)
};

// Where to stand to use the house PC ([pkp] server_pc_spot); none: the save already stands there facing it.
struct Spot {
    bool set = false;
    float x = 0, z = 0, heading = 0;
};

void start(const Spot& pc);
void tick(const Observed& o, Clock::time_point now);   // the game thread
bool hosting();                                        // the game is the host of a Link Play session
Clock::time_point idle_since();                        // when the server last stopped hosting (start: when the driver started)
const char* phase();                                   // the driver's step, for the log and the health file

}  // namespace nxrt::games::pkp::server_drive
