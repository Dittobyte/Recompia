// SPDX-License-Identifier: GPL-3.0-or-later
// Pokémon Pokopia: repair of the shared player UUID (pkp_save_uuid.cpp, [pkp] uuid_repair).
// Every save is given a player UUID at new game (main 0x5aef60, nn::util::GenerateUuid at 0x5af08c), and Link Play's host refuses a
// visitor with its own UUID (0x5463c0, error 9005). Until GetInfo RandomEntropy came from the OS (src/kernel/svc_info.cpp) it was one
// fixed value, so every save made with this runtime got the same UUID, b9ae85ed-20e7-4f6b-89a1-9f30fcf9f0f9, and no two players could
// visit each other. At start, before the game reads its save, a save with that UUID gets a fresh random one in every place it is stored:
// the owner stamps in CMNDAT (G00 and its backup B00; zlib from 0x130, end offset at +0x10) and the plain copy in S00/SYDAT. STGDAT has
// none. A copy of the account folder is kept first, in <save dir>/uuid-backup/<time>/.
// The same rewrite gives any save a new UUID on request (save_uuid_renew): the dedicated server's save copy, so the player it was copied
// from can visit it (server/pkp_server.h).
#pragma once

#include <cstdint>
#include <string>

#include "core/pkp_feature.h"

namespace nxrt::games::pkp {

// Runs once per process; does nothing when [pkp] uuid_repair = false, without a save, or when the save has another UUID. Logged.
void save_uuid_repair();
// The player UUID of the save (the plain copy in S00/SYDAT.BIN, 16 bytes in the order the save stores them). False without a save.
bool save_uuid_read(uint8_t out[16]);
// A UUID as text (8-4-4-4-12 hex digits, in that order).
std::string save_uuid_text(const uint8_t* uuid);
// Gives the save a new random player UUID in every place the current one is stored, with the same backup and checks as the repair. Before
// the game reads its save (a feature's install). *old_id, *new_id: the UUIDs; false with *why when nothing was changed.
bool save_uuid_renew(uint8_t old_id[16], uint8_t new_id[16], std::string* why);
// The registry's first feature: its install runs the repair, before the game is loaded (so before it reads its save).
extern const Feature kSaveUuidFeature;

}  // namespace nxrt::games::pkp
