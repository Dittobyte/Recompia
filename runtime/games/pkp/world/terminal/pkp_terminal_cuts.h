// SPDX-License-Identifier: GPL-3.0-or-later
// Terminal client: clean server-authoritative mutation-cut hooks so native Pokopia UI, targeting, abilities, and animations
// work 1:1 while every world/bag/shop/PC/craft mutation runs on the server and replicates back via apply.
#pragma once
#include <cstdint>
#include <vector>

#include "core/pkp_hook_set.h"
#include "world/proto/pkp_world_proto.h"

namespace nxrt::games::pkp::world::terminal::cuts {

inline constexpr double kPickupRepeatSeconds = 0.5;
inline constexpr uint32_t kMenuSeqBase = 0x20000000u;

void install(HookSet& hooks, uint64_t base);
void remove();
std::vector<proto::Intent> take_intents();
std::vector<proto::CraftResult> take_crafts();

}  // namespace nxrt::games::pkp::world::terminal::cuts
