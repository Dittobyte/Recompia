// SPDX-License-Identifier: GPL-3.0-or-later
// Terminal client: native Pokopia Message & Choice window driver for server-run talks (speaker-only, zero ImGui, zero talk_ui).
#pragma once
#include <cstdint>
#include <vector>

#include "core/pkp_hook_set.h"
#include "world/proto/pkp_world_proto.h"

struct Ctx;

namespace nxrt::games::pkp::world::terminal::talk {

inline constexpr uint32_t kSeqBase = 0x40000000u;
inline constexpr double kAskSeconds = 4.0;
inline constexpr double kQueuedSeconds = 30.0;

void install(HookSet& hooks, uint64_t base);
void remove();
void clear();
bool open();

// Programmatically request a talk with a resident (used by dev console).
bool request_talk(uint16_t chara, uint16_t actor_id);

void on_present(const proto::Present& p);
void game_frame(::Ctx* c, bool stage_up);
std::vector<proto::Intent> take_intents();
std::vector<proto::Answer> take_answers();

}  // namespace nxrt::games::pkp::world::terminal::talk
