// SPDX-License-Identifier: GPL-3.0-or-later
// Pokémon Pokopia: the SDK's fibers on host fibers. The game's online library (NPLN) runs each request as an nn::async fiber task; the
// SDK's fiber switch cannot run as lifted code (nxrt/guest_fiber.h). One entry hook on nn::os::detail::DispatchFiberContext in the sdk
// module (recomp/games/pkp/sdk.sites) hands every switch to the runtime.
#pragma once
#include "core/pkp_feature.h"

namespace nxrt::games::pkp {

extern const Feature kFibersFeature;

}  // namespace nxrt::games::pkp
