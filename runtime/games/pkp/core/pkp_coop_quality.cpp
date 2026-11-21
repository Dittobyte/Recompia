// SPDX-License-Identifier: GPL-3.0-or-later
// Game layer: log lines for the game's link quality (pkp_coop_internal.h; RE: modding-docs coop-v2/UNSTABLE-RE.md).
//
// The "connection is unstable" message and the signal icon come only from the game's link-quality step 0x53ca60 (the network manager's
// tick): the worst member's ping (mean of the last ten ping-to-pong round trips, ms; NM+0xb337c) and loss (10000 minus the ratio of
// pongs taken to pings sent, 1/10000; NM+0xb3378) give the level NM+0xb336c (0 good, 1 and 2 unstable, 3 the 20 s self-disconnect).
// Nothing here changes the level. At the simulation step's entry (after the network tick, before the HUD reads it) this says:
//   - when the level changes, with every member's link record: its ping, loss, pings sent, pongs taken, pings waiting for a pong
//     and the newest round trip;
//   - each single round trip over the game's first threshold (kSlowTrip), so a notice can be tied to a moment (a request, a save,
//     a stall) in a run's log.
// The members are walked the way the step walks them: the member list (NM+0xb3298 handle, cached at +0xb32a0 under the generation
// at +0xb32a8) through the game's own iterator (0x66ae40 first, 0x692c60 next), this process's own entry (+0x3b0) skipped. A
// member's link record is the node of the tree at registry+0xd8 (registry = 0x190 into the object cached at member+0x130) whose key
// (+0xb8) equals member+0x348, found with the game's own compare (0x1b7f9d0 less, 0x1b7f960 greater), as 0x1b19c60 finds it.
#include "core/pkp_coop_internal.h"
#include "core/pkp_guest.h"
#include "core/pkp_layout.h"

#include <cstdio>
#include <string>

#include "nxrt/log.h"
#include "nxrt/qpc.h"

namespace nxrt::games::pkp::coop::quality {

namespace {

constexpr const char* kTag = "pkp";
constexpr double kLogGap = 2.0;        // seconds between two level lines
constexpr double kTripGap = 1.0;       // seconds between two slow-trip lines
constexpr uint32_t kSlowTrip = 330;    // ms: the level-1 threshold of the ten-trip mean
constexpr int kMaxMembers = 8;
constexpr int kMaxDepth = 32;          // the link tree is small (one record per peer address)

// The KTGL handle table (*(main + kHandles)): +0xc u8 "generations on", +0x10 the current generation; 0x1adc580(table, handle,
// &gen) resolves a handle. The iterator's end sentinel: *(main + kIterEnd) + 8.
constexpr uint64_t kHandles = 0x3484e38, kIterEnd = 0x3485a50;
constexpr uint64_t kResolve = 0x1adc580, kIterFirst = 0x66ae40, kIterNext = 0x692c60;
constexpr uint64_t kQualityRatio = 0x1b6d95c, kPingMean = 0x1b6e534, kKeyLess = 0x1b7f9d0, kKeyGreater = 0x1b7f960;
// NM fields of the step: its state (>= 3 runs it), the member list's cached pointer and generation (its handle is NM+0xb3298).
constexpr uint64_t kNmStepState = 0xb3360, kNmMembersPtr = 0xb32a0, kNmMembersGen = 0xb32a8;
// Member fields: +0x3b0 u8 this process's own entry; +0x128 handle / +0x130 cached object / +0x138 generation of the link owner;
// +0x348 the link key. Registry = object + 0x190, tree root at registry + 0xd8, node children +0 (less) / +8 (greater).
constexpr uint64_t kMemberSelf = 0x3b0, kMemberOwner = 0x128, kMemberOwnerPtr = 0x130, kMemberOwnerGen = 0x138, kMemberKey = 0x348;
constexpr uint64_t kOwnerRegistry = 0x190, kRegistryRoot = 0xd8;
// Link record (node) fields: +0xb8 key, +0xf0 u32 pings waiting (cleared by a pong), +0x118 u64 pings sent, +0x120 u64 pongs taken,
// +0x344 u32 sum of the ring, +0x348 u16[10] round trips (ms), +0x35c u16 next ring index, +0x35e u16 samples.
constexpr uint64_t kNodeKey = 0xb8, kNodeWaiting = 0xf0, kNodeSent = 0x118, kNodeTaken = 0x120, kNodeRing = 0x348;
constexpr uint64_t kNodeRingNext = 0x35c, kNodeRingCount = 0x35e;
constexpr int kRing = 10;

struct Peer {
    uint64_t node = 0;
    uint32_t ping = 0;    // the game's mean (0x1b6e534)
    uint32_t loss = 0;    // 10000 - 0x1b6d95c
    uint64_t sent = 0, taken = 0;
    uint32_t waiting = 0;
    uint16_t next = 0, count = 0, newest = 0;
};

struct Seen {
    uint64_t node = 0;
    uint16_t next = 0, count = 0;
};

struct State {
    uint32_t level = 0;
    double logged = -100.0;
    double trip_logged = -100.0;
    Seen seen[kMaxMembers];
};
State& st() {
    static State s;
    return s;
}

uint64_t generation(uint64_t table) { return guest::rd<uint8_t>(table + 0xc) ? guest::rd<uint64_t>(table + 0x10) : 0; }

// The link record of one member, or 0.
uint64_t link_record(::Ctx* c, uint64_t table, uint64_t member, uint64_t sp) {
    uint64_t owner = guest::rd<uint64_t>(member + kMemberOwnerPtr);
    if (guest::rd<uint64_t>(member + kMemberOwnerGen) != generation(table)) {
        owner = guest::call(c, base() + kResolve, table, guest::rd<uint64_t>(member + kMemberOwner), member + kMemberOwnerGen, 0, 0, sp);
        guest::wr<uint64_t>(member + kMemberOwnerPtr, owner);
    }
    if (!guest::ok(owner + kOwnerRegistry, kRegistryRoot + 8)) return 0;
    uint64_t node = guest::rd<uint64_t>(owner + kOwnerRegistry + kRegistryRoot);
    const uint64_t key = member + kMemberKey;
    for (int depth = 0; node && depth < kMaxDepth; ++depth) {
        if (!guest::ok(node, kNodeRingCount + 2)) return 0;
        if (guest::call(c, base() + kKeyLess, node + kNodeKey, key, 0, 0, 0, sp) & 1)
            node = guest::rd<uint64_t>(node + 0);
        else if (guest::call(c, base() + kKeyGreater, node + kNodeKey, key, 0, 0, 0, sp) & 1)
            node = guest::rd<uint64_t>(node + 8);
        else
            return node;
    }
    return 0;
}

// Every member but this process, as the step 0x53ca60 sees them; returns how many were filled.
int members(::Ctx* c, uint64_t nm, Peer (&out)[kMaxMembers]) {
    const uint64_t table = guest::rd<uint64_t>(base() + kHandles);
    if (!guest::ok(table, 0x18)) return 0;
    // the cached list only (the step resolves it under its mutex each frame; a stale generation waits a frame)
    if (guest::rd<uint64_t>(nm + kNmMembersGen) != generation(table)) return 0;
    const uint64_t list = guest::rd<uint64_t>(nm + kNmMembersPtr);
    const uint64_t end_obj = guest::rd<uint64_t>(base() + kIterEnd);
    if (!guest::ok(list, 8) || !guest::ok(end_obj, 0x10)) return 0;
    // guest stack: the iterator (0x20 bytes) below the caller's frame, the calls below it
    const uint64_t iter = (c->x[31] - 0x100) & ~0xfull;
    const uint64_t sp = iter - 0x100;
    guest::call(c, base() + kIterFirst, iter, list, 0xffffffffull, 0, 0, sp);
    int n = 0;
    for (int guard = 0; guard < 64 && n < kMaxMembers; ++guard) {
        const uint64_t handle = guest::rd<uint64_t>(iter + 8);
        if (handle == guest::rd<uint64_t>(end_obj + 8)) break;
        uint64_t member = guest::rd<uint64_t>(iter + 0x10);
        if (guest::rd<uint64_t>(iter + 0x18) != generation(table)) {
            member = guest::call(c, base() + kResolve, table, handle, iter + 0x18, 0, 0, sp);
            guest::wr<uint64_t>(iter + 0x10, member);
        }
        if (guest::ok(member, kMemberKey + 8) && !guest::rd<uint8_t>(member + kMemberSelf)) {
            Peer& p = out[n++];
            p.ping = static_cast<uint32_t>(guest::call(c, base() + kPingMean, member, 0, 0, 0, 0, sp));
            p.loss = 10000u - static_cast<uint32_t>(guest::call(c, base() + kQualityRatio, member, 0, 0, 0, 0, sp));
            p.node = link_record(c, table, member, sp);
            if (p.node) {
                p.waiting = guest::rd<uint32_t>(p.node + kNodeWaiting);
                p.sent = guest::rd<uint64_t>(p.node + kNodeSent);
                p.taken = guest::rd<uint64_t>(p.node + kNodeTaken);
                p.next = guest::rd<uint16_t>(p.node + kNodeRingNext);
                p.count = guest::rd<uint16_t>(p.node + kNodeRingCount);
                if (p.count) p.newest = guest::rd<uint16_t>(p.node + kNodeRing + 2 * ((p.next + kRing - 1) % kRing));
            }
        }
        guest::call(c, base() + kIterNext, iter, 0, 0, 0, 0, sp);
    }
    return n;
}

std::string describe(const Peer* peers, int n) {
    std::string s;
    char buf[200];
    for (int i = 0; i < n; ++i) {
        const Peer& p = peers[i];
        if (p.node)
            std::snprintf(buf, sizeof(buf), "; peer %d: ping %u ms, loss %u, pings sent %llu, pongs taken %llu, waiting %u, newest trip %u ms",
                          i, p.ping, p.loss, static_cast<unsigned long long>(p.sent), static_cast<unsigned long long>(p.taken), p.waiting,
                          p.newest);
        else
            std::snprintf(buf, sizeof(buf), "; peer %d: ping %u ms, loss %u, no link record", i, p.ping, p.loss);
        s += buf;
    }
    return s;
}

}  // namespace

int on_sim_step(::Ctx* c) {
    if (!link::in_session()) return 0;
    const uint64_t nm = guest::rd<uint64_t>(base() + layout::kNetManager);
    if (!guest::ok(nm, layout::kNetQualityPing + 4)) return 0;
    if (guest::rd<uint32_t>(nm + kNmStepState) < 3) return 0;   // the step does not run yet
    Peer peers[kMaxMembers];
    const int n = members(c, nm, peers);
    State& s = st();
    const double now = qpc::seconds();

    // each new round trip over kSlowTrip (the ring moved since the last frame)
    for (int i = 0; i < n; ++i) {
        const Peer& p = peers[i];
        Seen& seen = s.seen[i];
        const bool moved = p.node && seen.node == p.node && (p.next != seen.next || p.count != seen.count);
        if (moved && p.newest >= kSlowTrip && now - s.trip_logged >= kTripGap) {
            s.trip_logged = now;
            NXLOG_I(kTag, "Co-op link: a slow round trip, %u ms, to peer %d (mean %u ms, pings sent %llu, pongs taken %llu, waiting %u)",
                    p.newest, i, p.ping, static_cast<unsigned long long>(p.sent), static_cast<unsigned long long>(p.taken), p.waiting);
        }
        seen.node = p.node;
        seen.next = p.next;
        seen.count = p.count;
    }

    const uint32_t level = guest::rd<uint32_t>(nm + layout::kNetQualityLevel);
    if (level == s.level || now - s.logged < kLogGap) return 0;
    s.level = level;
    s.logged = now;
    NXLOG_I(kTag, "Co-op link: the game's quality level is now %u (ping %d ms, loss %d/10000)%s", level,
            guest::rd<int32_t>(nm + layout::kNetQualityPing), guest::rd<int32_t>(nm + layout::kNetQualityLoss),
            describe(peers, n).c_str());
    return 0;
}

void reset() { st() = State{}; }

}  // namespace nxrt::games::pkp::coop::quality
