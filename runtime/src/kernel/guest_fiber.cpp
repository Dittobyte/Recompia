// SPDX-License-Identifier: GPL-3.0-or-later
// Guest fibers on host fibers (nxrt/guest_fiber.h).
//
// What the SDK's DispatchFiberContext does (read in the lifted sdk of NintendoSDK 20.x, nn::os::detail, AArch64): it pushes a 240-byte
// frame on the running stack {x0 slot = 0, x19..x28, x29, x30, x2 slot = 0, v8..v15}, stores the frame address in *from, loads the frame
// address from *to, pops that frame (x0 = frame[0], x1 = frame[104]) and returns to its x30. A fiber that has not run yet has a frame
// made by FiberImplByHorizon::InitializeImpl at the top of its stack: frame[0] = the FiberType, frame[96] = its entry with bit 0 set;
// the dispatcher clears the bit and jumps there (the entry runs the fiber function and switches away at its end, never returning).
// `from` and `to` point into the FiberType (+80); a thread that is not on a fiber uses a FiberType on its stack. FiberType +32 is the
// state byte (4 = finished, set by the entry before its last switch).
//
// Here each context is a host fiber with its own Ctx, keyed by its slot address. The frame is still written and *from still set, so the
// guest data looks as it does on the console (the "not run yet" test reads it). A finished fiber's host fiber is deleted by whoever runs
// next on that thread; a slot whose frame is fresh again (InitializeFiber on a reused FiberType) replaces a stale record.
#include "nxrt/guest_fiber.h"

#include <cstring>
#include <mutex>
#include <unordered_map>
#include <vector>

#include "host_fiber.h"
#include "nxrt/config.h"
#include "nxrt/dispatch.h"
#include "nxrt/log.h"
#include "nxrt/memory.h"
#include "../eh/eh_internal.h"

namespace nxrt {

namespace {

constexpr const char* kTag = "fiber";
constexpr uint64_t kFrameSize = 240, kFrameX19 = 8, kFrameX30 = 96, kFrameX1 = 104, kFrameV8 = 112;
constexpr uint64_t kSlotInFiber = 80, kFiberState = 32;
constexpr uint8_t kStateFinished = 4;

struct Rec {
    void* host = nullptr;
    ::Ctx* ctx = nullptr;                       // owned when `own`; a thread's own context uses the thread's Ctx
    bool own = false;
    std::vector<eh::detail::CatchRec*> catches;   // the context's guest catch frames while it is not running
};

struct State {
    std::mutex mu;
    std::unordered_map<uint64_t, Rec*> by_slot;
    uint64_t made = 0, freed = 0;
};
State& st() {
    static State s;
    return s;
}

template <class T> T rd(uint64_t a) { T v; std::memcpy(&v, reinterpret_cast<const void*>(a), sizeof(T)); return v; }
template <class T> void wr(uint64_t a, T v) { std::memcpy(reinterpret_cast<void*>(a), &v, sizeof(T)); }

// The record a finished context left for the next one on this thread to free. Reached only through functions that are never inlined:
// a context can continue on another thread, and code that kept a thread-local address across the switch would use the old thread's.
thread_local Rec* t_reap = nullptr;

#if defined(_MSC_VER)
#define NXRT_NOINLINE __declspec(noinline)
#else
#define NXRT_NOINLINE __attribute__((noinline))
#endif

void free_rec(Rec* r) {
    if (r->own) {
        if (r->host) kernel::host_fiber_delete(r->host);
        delete r->ctx;
    }
    delete r;
    st().freed++;
}

// Before leaving: the running context's catch frames go with it; `dead` (the context being left, finished) is handed to the next one.
NXRT_NOINLINE void before_switch(Rec* self, Rec* dead) {
    self->catches = std::move(eh::detail::catch_stack());
    eh::detail::catch_stack().clear();
    t_reap = dead;
}

// After arriving (first run or resumed), on the thread that now runs the context.
NXRT_NOINLINE void after_switch(Rec* self) {
    eh::detail::catch_stack() = std::move(self->catches);
    self->catches.clear();
    if (Rec* dead = t_reap) {
        t_reap = nullptr;
        std::lock_guard<std::mutex> lk(st().mu);
        free_rec(dead);
    }
}

void fiber_body(void* arg) {
    Rec* self = static_cast<Rec*>(arg);
    after_switch(self);
    const uint64_t entry = self->ctx->x[30];
    dispatch_call(self->ctx, entry);
    // The SDK's fiber entry switches away for good at its end; coming back here means the guest data was not what this file expects.
    NXLOG_E(kTag, "fiber entry %llx returned", static_cast<unsigned long long>(entry));
    trap("guest fiber entry returned", entry);
}

size_t host_stack_bytes() {
    static const size_t n = [] {
        const int64_t mb = config_get_int("threads", "host_stack_mb", 64);
        return static_cast<size_t>((mb < 1 ? 64 : mb) << 20);
    }();
    return n;
}

}  // namespace

void guest_fiber_dispatch(::Ctx* c) {
    State& s = st();
    const uint64_t from = c->x[0], to = c->x[1];
    if (!mem::is_mapped(from, 8) || !mem::is_mapped(to, 8)) trap("DispatchFiberContext: bad context pointers", from);

    // The frame the SDK pushes, and *from, as on the console.
    const uint64_t frame = c->x[31] - kFrameSize;
    wr<uint64_t>(frame, 0);
    for (int i = 0; i < 12; ++i) wr<uint64_t>(frame + kFrameX19 + 8 * i, c->x[19 + i]);   // x19..x30
    wr<uint64_t>(frame + kFrameX1, 0);
    for (int i = 0; i < 8; ++i) std::memcpy(reinterpret_cast<void*>(frame + kFrameV8 + 16 * i), &c->v[8 + i], 16);
    wr<uint64_t>(from, frame);

    const uint64_t to_frame = rd<uint64_t>(to);
    if (!mem::is_mapped(to_frame, kFrameSize)) trap("DispatchFiberContext: target has no saved context", to);
    const bool fresh = (rd<uint64_t>(to_frame + kFrameX30) & 1) != 0;
    const bool finished = rd<uint8_t>(from - kSlotInFiber + kFiberState) == kStateFinished;

    void* const here = kernel::host_fiber_self();
    Rec* self = nullptr;
    Rec* target = nullptr;
    {
        std::lock_guard<std::mutex> lk(s.mu);
        Rec*& mine = s.by_slot[from];
        if (mine && mine->host != here) {   // a record of an earlier use of this slot (a thread's stack slot, a FiberType used again)
            free_rec(mine);
            mine = nullptr;
        }
        if (!mine) {
            mine = new Rec;
            mine->host = here;
            mine->ctx = c;
            s.made++;
        }
        self = mine;
        if (finished) s.by_slot.erase(from);

        auto it = s.by_slot.find(to);
        if (fresh) {
            if (it != s.by_slot.end()) {
                if (it->second->host != here) free_rec(it->second);
                s.by_slot.erase(it);
            }
            target = new Rec;
            target->own = true;
            target->ctx = new ::Ctx(*c);          // the control registers and the thread pointers of the thread that starts it
            ::Ctx* t = target->ctx;
            t->x[0] = rd<uint64_t>(to_frame);
            for (int i = 0; i < 12; ++i) t->x[19 + i] = rd<uint64_t>(to_frame + kFrameX19 + 8 * i);
            t->x[1] = rd<uint64_t>(to_frame + kFrameX1);
            for (int i = 0; i < 8; ++i) std::memcpy(&t->v[8 + i], reinterpret_cast<const void*>(to_frame + kFrameV8 + 16 * i), 16);
            t->x[2] = to_frame;
            t->x[31] = to_frame + kFrameSize;
            t->x[30] &= ~uint64_t{1};
            t->ex_addr = ~0ull;
            t->in_import = nullptr;
            t->import_id = 0;
            target->host = kernel::host_fiber_create(host_stack_bytes(), &fiber_body, target);
            if (!target->host) trap("guest fiber: no host fiber", to);
            s.by_slot[to] = target;
            s.made++;
            NXLOG_D(kTag, "new fiber: slot %llx entry %llx stack %llx (%llu made, %llu freed)", static_cast<unsigned long long>(to),
                    static_cast<unsigned long long>(t->x[30]), static_cast<unsigned long long>(t->x[31]),
                    static_cast<unsigned long long>(s.made), static_cast<unsigned long long>(s.freed));
        } else {
            if (it == s.by_slot.end()) trap("DispatchFiberContext: target context is not known", to);
            target = it->second;
        }
    }

    // The thread pointer registers belong to the thread, not to the context: the one that continues it runs on this thread.
    target->ctx->tpidr = c->tpidr;
    target->ctx->tpidrro = c->tpidrro;
    target->ctx->fpcr = c->fpcr;

    before_switch(self, finished ? self : nullptr);
    kernel::host_fiber_switch(target->host);
    after_switch(self);

    // Resumed: what the SDK's pop leaves in the argument registers (the callee-saved ones never left this Ctx).
    c->x[0] = 0;
    c->x[1] = 0;
    c->x[2] = frame;
}

}  // namespace nxrt
