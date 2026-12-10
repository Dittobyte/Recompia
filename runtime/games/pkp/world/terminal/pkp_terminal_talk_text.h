// SPDX-License-Identifier: GPL-3.0-or-later
// Terminal client: feeds server-expanded talk text strings into the game's native tag expansion (kTextExpand).
#pragma once
#include <cstdint>
#include <vector>

#include "core/pkp_hook_set.h"
#include "world/proto/pkp_world_proto.h"

namespace nxrt::games::pkp::world::terminal::talk_text {

void install(HookSet& hooks, uint64_t base);
void remove();
void set(uint32_t talk, const std::vector<proto::TextPair>& texts);
void clear(const char* why);

}  // namespace nxrt::games::pkp::world::terminal::talk_text
