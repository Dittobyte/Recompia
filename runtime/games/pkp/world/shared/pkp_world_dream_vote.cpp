// SPDX-License-Identifier: GPL-3.0-or-later
// World server mode: the votes of the Dream Island scripts (pkp_world_dream_vote.h).
#include "world/shared/pkp_world_dream_vote.h"

#include <atomic>

#include "core/pkp_guest.h"
#include "core/pkp_hook_set.h"
#include "core/pkp_layout.h"
#include "nxrt/log.h"
#include "nxrt/qpc.h"
#include "world/proto/pkp_world_proto.h"

namespace nxrt::games::pkp::world::dream_vote {
namespace {

namespace L = layout;
using proto::kTag;

constexpr uint8_t kEnter = 2, kLeave = 3;   // the kinds of kVoteOpen
uint64_t g_base = 0;
bool (*g_on)() = nullptr;
std::atomic<uint8_t> g_vote{0};   // the kind of the Dream Island vote that did not open, 0: none
std::atomic<double> g_vote_s{0.0};

// Online, a script asks all players before some trips and holds this player until the host has counted the votes. The dedicated server
// counts none. Told that no vote opened, the script goes on at once with the game's own result for that case, and the player is free.
int on_vote_open(::Ctx* c, uint64_t, void*) {
    if (!g_on()) return 0;
    const unsigned kind = unsigned(c->x[1] & 0xff);
    const uint64_t target = c->x[2];
    reset();
    if (kind == kEnter || kind == kLeave) {
        g_vote_s.store(qpc::seconds(), std::memory_order_release);
        g_vote.store(static_cast<uint8_t>(kind), std::memory_order_release);
    }
    NXLOG_I(kTag, "travel: the game wanted a vote (kind %u, target %u): none opens, its script goes on", kind,
            guest::ok(target, 1) ? unsigned(guest::rd<uint8_t>(target)) : 0u);
    c->x[0] = 0;
    return 1;
}

// When on_vote_open returns 0, the game's poll fallback (0x4baea8) writes goes=0 into the row of the vote's kind, and the script's check of
// that row (0x4f2400/0x4f2900/0x4f3254 to an island, 0x4f3640 home) queues the event for a cancelled trip instead of 0xfc8. For the Dream
// vote that did not open (within 1 s) the checked register gets 1, so the game's own 0xfc8 script runs.
int pass(::Ctx* c, uint8_t kind, int reg) {
    if (!g_on()) return 0;
    uint8_t want = kind;
    if (!g_vote.compare_exchange_strong(want, 0, std::memory_order_acq_rel)) return 0;
    const double dt = qpc::seconds() - g_vote_s.load(std::memory_order_acquire);
    g_vote_s.store(0.0, std::memory_order_release);
    if (dt < 0.0 || dt > 1.0) {
        NXLOG_W(kTag, "travel: Dream vote (kind %u) is too old (%.2f s since it was wanted): not applied", unsigned(kind), dt);
        return 0;
    }
    if ((c->x[reg] & 0xff) == 0) {
        c->x[reg] = 1;
        NXLOG_I(kTag, "travel: Dream vote (kind %u) counts as agreed, %.3f s after it was wanted: the game's own trip script runs", unsigned(kind), dt);
    }
    return 0;
}
int on_enter_result(::Ctx* c, uint64_t, void*) { return pass(c, kEnter, 9); }
int on_leave_result(::Ctx* c, uint64_t, void*) { return pass(c, kLeave, 8); }

// In 0x4f2d68 (enter) and 0x4f3ddc (leave), IsVisitor (0x39f44) skips kDreamIslandEnter / kDreamIslandLeave on native visitors,
// and 0x20f10 sends a duplicate native IslandCommand packet. Clear w0 at both checks.
int on_script_clear_x0(::Ctx* c, uint64_t, void*) {
    if (g_on()) c->x[0] = 0;
    return 0;
}

// Right after kDreamIslandEnter / kDreamIslandLeave, 0x4f2d68 (L_71004f3068) and 0x4f3ddc (L_71004f3f9c) set
// *(main + kDreamEventLockRoot) + kDreamEventLockOff = 1 and lock the player actor in state 0x15. In co-op the server
// decides whether the trip happens (and may refuse or time out), so clear the lock byte and skip the 0x15 actor lock.
int on_script_skip_lock(::Ctx* c, uint64_t, void*) {
    if (!g_on()) return 0;
    if (L::kDreamEventLockRoot) {
        const uint64_t obj = guest::deref(g_base + L::kDreamEventLockRoot);
        if (obj && guest::ok(obj + L::kDreamEventLockOff, 1)) guest::wr<uint8_t>(obj + L::kDreamEventLockOff, 0);
    }
    c->x[0] = 0;
    return 0;
}

}  // namespace

void reset() {
    g_vote.store(0, std::memory_order_release);
    g_vote_s.store(0.0, std::memory_order_release);
}

void install(HookSet& hooks, uint64_t base, bool (*on)()) {
    g_base = base;
    g_on = on;
    reset();
    if (L::kVoteOpen) hooks.add_entry(base + L::kVoteOpen, &on_vote_open);
    if (L::kDreamVoteResult0) hooks.add_mid(base + L::kDreamVoteResult0, &on_enter_result);
    if (L::kDreamVoteResult1) hooks.add_mid(base + L::kDreamVoteResult1, &on_enter_result);
    if (L::kDreamVoteResult2) hooks.add_mid(base + L::kDreamVoteResult2, &on_enter_result);
    if (L::kDreamLeaveVoteResult) hooks.add_mid(base + L::kDreamLeaveVoteResult, &on_leave_result);
    if (L::kDreamEnterVisitor) hooks.add_mid(base + L::kDreamEnterVisitor, &on_script_clear_x0);
    if (L::kDreamEnterNetSend) hooks.add_mid(base + L::kDreamEnterNetSend, &on_script_clear_x0);
    if (L::kDreamEnterLock) hooks.add_mid(base + L::kDreamEnterLock, &on_script_skip_lock);
    if (L::kDreamLeaveVisitor) hooks.add_mid(base + L::kDreamLeaveVisitor, &on_script_clear_x0);
    if (L::kDreamLeaveNetSend) hooks.add_mid(base + L::kDreamLeaveNetSend, &on_script_clear_x0);
    if (L::kDreamLeaveLock) hooks.add_mid(base + L::kDreamLeaveLock, &on_script_skip_lock);
}
}  // namespace nxrt::games::pkp::world::dream_vote
