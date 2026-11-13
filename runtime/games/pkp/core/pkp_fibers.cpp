// SPDX-License-Identifier: GPL-3.0-or-later
// Pokémon Pokopia: guest fibers (pkp_fibers.h). The address is the sdk module's of the 2.0.1 update (base 0x7500000000):
//   0x750014f648  nn::os::detail::DispatchFiberContext(FiberContextForHorizon** from, FiberContextForHorizon** to), the one place the
//                 SDK switches fibers (SwitchToFiber and the fiber entry's last switch both end in it).
#include "core/pkp_fibers.h"

#include "nxrt/guest_fiber.h"

namespace nxrt::games::pkp {

namespace {

constexpr uint64_t kDispatchFiberContext = 0x750014f648;

int hook_dispatch(::Ctx* c, uint64_t, void*) {
    guest_fiber_dispatch(c);
    return 1;   // the whole function was done on the host
}

void install(const FeatureInstall& in) { in.hooks.add_entry(kDispatchFiberContext, &hook_dispatch); }

}  // namespace

const Feature kFibersFeature = {.name = "fibers", .install = &install};

}  // namespace nxrt::games::pkp
