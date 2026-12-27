// SPDX-License-Identifier: GPL-3.0-or-later
// Clean-room terminal client: the return home that ends in another area (#1517). The game queues an event for it while the area loads, and
// only that event's script moves the player to the home. The client's frame drops the other events of an arrival; this one it keeps, starts it
// once the own body has been made again, and leaves the player where the event does. All on the game thread.
#pragma once
#include <cstdint>

#include "world/client/pkp_world_own_player.h"

struct Ctx;

namespace nxrt::games::pkp::world::terminal::return_home {

inline constexpr double kStartSeconds = 15.0;   // from the ready body until the event runs
inline constexpr double kEndSeconds = 60.0;     // from the area's first frame until it is over: its window waits for a press

void reset();                      // another area, or none
void first_frame(uint64_t base);   // an area's first frame, before anything is dropped: is there such an event?
bool is_event(unsigned event);
client::own_player::HomeArrival arrival();
// Goes in place of the game's world step while that one waits for the session.
void scan_step(::Ctx* c, uint64_t base);
// Before the queue's step. Wait: leave the queue and the runner alone. GaveUp: drop the event, it must not start any more.
enum class Turn : uint8_t { Go, Wait, Ended, GaveUp };
Turn turn(uint64_t base, uint64_t queue, uint64_t runner);
void watch(::Ctx* c, uint64_t base);   // log only: what the event waits for, on each change and every few seconds

}  // namespace nxrt::games::pkp::world::terminal::return_home
