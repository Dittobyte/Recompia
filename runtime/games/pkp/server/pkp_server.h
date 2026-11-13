// SPDX-License-Identifier: GPL-3.0-or-later
// Pokémon Pokopia, dedicated server (pkp_server.cpp): with [pkp] server = true the game runs with nobody at it and hosts Link Play for
// others, in every build (off by default). A port() feature of the registry (pkp_game.cpp), right after save_uuid: its install gives the
// save copy an identity of its own before the game reads it.
//   identity  the save's player UUID is replaced once by one of its own (pkp_save_uuid.h save_uuid_renew), recorded in
//             <save dir>/server-identity.txt, so the owner of the save it was copied from can visit (no error 9005)
//   hosting   boot -> title -> world -> the house PC -> Link Play -> Invite Others to Visit -> Local connection -> no Link Code, then
//             watches the session (GameMgr+0x90) and does it again when the session ends (pkp_server_drive.cpp)
//   name      the host's name in the network is [pkp] server_name (services_api.h ldnapi::set_host_name)
//   log       every state change, join, refusal, leave and a stats line in [pkp] server_log (pkp_server_log.h)
//   watchdog  [pkp] server_health_file rewritten every 10 s; not hosting (or hosting with the relay room closed) for server_stuck_minutes,
//             or no game frame for 2 minutes: the process ends with exit code 3 or 4 (nxrt/supervise.h) so its supervisor starts it again
#pragma once
#include "core/pkp_feature.h"

namespace nxrt::games::pkp {

extern const Feature kServerFeature;

}  // namespace nxrt::games::pkp
