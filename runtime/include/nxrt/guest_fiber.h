// SPDX-License-Identifier: GPL-3.0-or-later
// Guest fibers: nn::os fibers (nn::os::SwitchToFiber and the code built on it, such as nn::async's fiber tasks) on host fibers.
//
// Lifted functions call each other as host calls, so a guest context is a host stack. The SDK switches fibers by swapping the guest
// stack pointer and the callee-saved registers in one function, nn::os::detail::DispatchFiberContext(from, to); that cannot work on one
// host stack. The game layer puts an entry hook on that function and hands every call to guest_fiber_dispatch, which gives each guest
// context its own host fiber and its own Ctx.
#pragma once
#include "nxrt/abi.h"

namespace nxrt {

// The whole of DispatchFiberContext(x0 = FiberContext** from, x1 = FiberContext** to) for the context running on `c`: leaves it, runs
// the other one, and returns when something dispatches back to `from`. The caller (an entry hook) then returns "handled". A context
// first reached here continues on its own Ctx; the thread pointer registers follow the thread that resumes it.
void guest_fiber_dispatch(::Ctx* c);

}  // namespace nxrt
