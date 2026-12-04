// SPDX-License-Identifier: GPL-3.0-or-later
// Game layer: seamless co-op's fruit trees, the ones a headbutt shakes (pkp_coop_internal.h). Log lines only (project rule 6.8): a
// tester saw a member's headbutt drop nothing, and which process failed is not proven.
//
// The game, 2.0.1a (static reading):
//   class vtable main+0x32669b0      a fruit tree (its rows: R+0xa27b98 + row * 0x48, 266 rows, the island file's berry tree rows;
//                                     kind 0x1ce reads R+0xa2c668 + row * 0x10 instead)
//   vt+0x1f8 0x7a97f0 -> 0x7a980c     a hit (w1 the move kind): returns while the cooldown +0x4c > 0 or a shake is pending (+0x80);
//                                     kinds 2, 3, 6, 7 and 0x5f..0x63 set +0x80 = 2 (kinds 2 and 3 also start the cooldown, 0x7a9198)
//   vt+0xb0 0x7a7440 (its tick)       +0x80 set: shake effect 0xe3 (0xa5998), then 0x7a82a0 drops the fruits, +0x80 = 0
//   0x7a82a0 (tree, w1)               for each hanging fruit (+0x50 + 4 * i >= 0, i < 6) with no fruit under it (+0x68 + 4 * i < 0):
//                                     IsVisitor (0x376c4, at 0x7a8344) skips the fall 0x93e2f0, and the host sends event 10 (0x4b1d54)
//   0x7a6e0c                          a fruit's world item create (0x7ab170): returns at once on a visitor
//   vt+0xa0 0x7a69c0                  setup: the row's fruit indices into +0x50 / +0x68 (on a visitor nothing is created)
// So on a member a headbutt only shakes its own copy: the fall is the host's (its 0x93e2f0 from main+0x7a837c, logged as "Co-op
// ground: host: world item #N falls"), replicated to the member (main+0x947e50). How a member's headbutt reaches the host's copy is
// not mapped; a member's log of 2026-12-03 has one that did (a fall 0.7 s later) and seven that did not.
//
// Lines (tag "Co-op trees:"): the fruit trees the placed-object map holds, when that count changes; for each tree within kNear of
// this player, its row, the hanging fruits and those under it (each with its world item's state), the cooldown and the pending
// shake, whenever one of them changes. A hit on this process's copy shows as the cooldown starting. Shared per-second budget.
#include "core/pkp_coop_internal.h"
#include "core/pkp_coop_standing.h"
#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "core/pkp_placed.h"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <unordered_map>

#include "nxrt/log.h"
#include "nxrt/qpc.h"

namespace nxrt::games::pkp::coop::trees {

namespace {

constexpr const char* kTag = "pkp";
constexpr uint64_t kTreeClass = 0x32669b0;   // main +: the vtable
constexpr uint64_t kKind = 0xa, kCell = 0x18, kCellZ = 0x1c, kRow = 0x44, kCooldown = 0x4c, kHanging = 0x50, kUnder = 0x68,
                   kShake = 0x80;
constexpr uint16_t kKindMask = 0x3ff;        // the base vt+0x50 0x9d05d4: u16 +0xa & 0x3ff
constexpr int kFruits = 6;
constexpr float kCellSize = 100.0f, kCellBase = 102400.0f, kCellMid = 50.0f;   // 0x7a79c8's cell -> world position
constexpr float kNear = 1200.0f;
constexpr double kScan = 0.2;
constexpr uint32_t kLinesPerSecond = 20;

struct Snap {
    int32_t row = -1, hanging[kFruits] = {}, under[kFruits] = {}, shake = 0;
    bool cooling = false;
    bool operator==(const Snap& o) const {
        return row == o.row && shake == o.shake && cooling == o.cooling && !std::memcmp(hanging, o.hanging, sizeof hanging) &&
               !std::memcmp(under, o.under, sizeof under);
    }
};
struct State {
    std::unordered_map<uint64_t, Snap> seen;   // tree object -> its state last logged (near trees only)
    double next = 0;
    long trees = -1;
    double budget_at = 0;
    uint32_t budget_used = 0, budget_dropped = 0;
};
State& st() {
    static State s;
    return s;
}

const char* role() {
    return link::is_authority() ? "host" : link::standing() == link::Standing::Member ? "member" : "solo";
}

bool budget() {
    State& s = st();
    const double now = qpc::seconds();
    if (now - s.budget_at >= 1.0) {
        if (s.budget_dropped) NXLOG_I(kTag, "Co-op trees: %u more lines in one second not written", s.budget_dropped);
        s.budget_at = now;
        s.budget_used = s.budget_dropped = 0;
    }
    if (s.budget_used < kLinesPerSecond) {
        ++s.budget_used;
        return true;
    }
    ++s.budget_dropped;
    return false;
}

Snap read(uint64_t t) {
    Snap s;
    s.row = guest::rd<int32_t>(t + kRow);
    s.shake = guest::rd<int32_t>(t + kShake);
    s.cooling = guest::rd<float>(t + kCooldown) > 0.0f;
    for (int i = 0; i < kFruits; ++i) {
        s.hanging[i] = guest::rd<int32_t>(t + kHanging + 4 * i);
        s.under[i] = guest::rd<int32_t>(t + kUnder + 4 * i);
    }
    return s;
}

std::string fruits(const int32_t (&idx)[kFruits]) {
    std::string out;
    for (int i = 0; i < kFruits; ++i) {
        if (idx[i] < 0) continue;
        char one[200];
        ground::describe(idx[i], one, sizeof one);
        if (!out.empty()) out += "; ";
        out += one;
    }
    return out.empty() ? "none" : out;
}

void say(uint64_t t, const Snap& now, const Snap* was, float x, float y, float z, float dist) {
    const uint32_t cell = guest::rd<uint32_t>(t + kCell);
    const char* what = !was                                  ? "comes near"
                       : now.cooling && !was->cooling        ? "is hit on this process's copy (its cooldown starts)"
                       : now.shake && !was->shake            ? "has a shake pending"
                                                             : "changes";
    NXLOG_I(kTag,
            "Co-op trees: %s: fruit tree (kind %u) at cell %d,%d,%d (%.0f, %.0f, %.0f), %.0f units away, %s: row %d, cooldown %.2f s, "
            "shake %d; hanging: %s; under it: %s",
            role(), static_cast<unsigned>(guest::rd<uint16_t>(t + kKind) & kKindMask), static_cast<int16_t>(cell & 0xffff),
            static_cast<int16_t>(cell >> 16), guest::rd<int16_t>(t + kCellZ), x, y, z, dist, what, now.row,
            guest::rd<float>(t + kCooldown), now.shake, fruits(now.hanging).c_str(), fruits(now.under).c_str());
}

}  // namespace

void tick(::Ctx* c, bool in_game) {
    State& s = st();
    if (!c || !link::in_session()) {
        if (!s.seen.empty() || s.trees >= 0) s = State{};
        return;
    }
    const double now = qpc::seconds();
    if (!in_game || now < s.next) return;
    s.next = now + kScan;
    const uint64_t me = local_player();
    if (!me || !guest::ok(me + layout::kPosition, 12)) return;
    const float px = guest::rd<float>(me + layout::kPosition), py = guest::rd<float>(me + layout::kPosition + 4),
                pz = guest::rd<float>(me + layout::kPosition + 8);
    const uint64_t cls = base() + kTreeClass;
    long trees = 0;
    std::unordered_map<uint64_t, Snap> near_now;
    const long nodes = placed::for_each(base(), [&](uint64_t, uint64_t obj) {
        if (!obj || !guest::ok(obj, kShake + 4) || guest::rd<uint64_t>(obj) != cls) return;
        ++trees;
        const uint32_t cell = guest::rd<uint32_t>(obj + kCell);
        const float x = static_cast<int16_t>(cell & 0xffff) * kCellSize - kCellBase + kCellMid;
        const float y = static_cast<int16_t>(cell >> 16) * kCellSize;
        const float z = guest::rd<int16_t>(obj + kCellZ) * kCellSize - kCellBase + kCellMid;
        const float dist = std::sqrt((x - px) * (x - px) + (y - py) * (y - py) + (z - pz) * (z - pz));
        if (dist > kNear) return;
        const Snap snap = read(obj);
        const auto was = s.seen.find(obj);
        const bool fresh = was == s.seen.end(), changed = fresh || !(was->second == snap);
        if (!changed || budget()) {
            if (changed) say(obj, snap, fresh ? nullptr : &was->second, x, y, z, dist);
            near_now[obj] = snap;
        } else if (!fresh) {
            near_now[obj] = was->second;   // not said: said at a later scan with budget left
        }
    });
    s.seen.swap(near_now);
    if (nodes >= 0 && trees != s.trees) {
        NXLOG_I(kTag, "Co-op trees: %s: %ld fruit trees in the placed-object map (%ld nodes), was %ld", role(), trees, nodes, s.trees);
        s.trees = trees;
    }
}

}  // namespace nxrt::games::pkp::coop::trees
