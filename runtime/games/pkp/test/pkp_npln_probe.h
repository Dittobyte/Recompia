// SPDX-License-Identifier: GPL-3.0-or-later
// Test tool (local probe branch only, never shipped): answers the game's NPLN gRPC calls in-process with the stand-in in
// pkp_npln_standin.h and logs every message, so a headless run can reach Cloud Island's Gamesync traffic with no server. Off unless
// NXRT_PKP_NPLN_PROBE=1; output and override files in NXRT_PKP_NPLN_DIR (default npln_capture). Only built with NXRT_TESTTOOLS.
#pragma once
#include "core/pkp_feature.h"

namespace nxrt::games::pkp {

extern const Feature kNplnProbeFeature;

}  // namespace nxrt::games::pkp
