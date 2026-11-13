// SPDX-License-Identifier: GPL-3.0-or-later
// Host fibers: a second host stack a host thread can switch to and from, the base of guest fibers (guest_fiber.cpp). Windows fibers on
// Windows, ucontext elsewhere. A fiber may be resumed by another thread than the one that left it, never by two at once.
#pragma once
#include <cstddef>

namespace nxrt::kernel {

using HostFiberFn = void (*)(void* arg);

// The calling thread's own context as a fiber (the thread becomes one on the first call). Valid until the thread ends.
void* host_fiber_self();
// A new fiber that runs fn(arg) on its own stack when first switched to. fn must not return. Null if it cannot be made.
void* host_fiber_create(size_t stack_bytes, HostFiberFn fn, void* arg);
// Leaves the running context and continues `to` (where it was left, or at its fn). Returns when something switches back.
void host_fiber_switch(void* to);
// Frees a fiber made by host_fiber_create that is not running and will not be resumed.
void host_fiber_delete(void* fiber);

}  // namespace nxrt::kernel
