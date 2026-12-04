// SPDX-License-Identifier: GPL-3.0-or-later
// Game layer: seamless co-op's ground items (RE: modding-docs coop-v2/GROUND-ITEMS-RE.md). Two systems put a pickable item on the
// ground: the drop manager (GM+0xb8, lists 1 and 2; a member's walk-over asks with request 0x1c, pkp_journal_items.cpp logs it) and
// the world item pool ([main+0x3561900] + 0xb5760, 0x1000 entities of 0xa0 bytes: crop and tree fruits, what a cut or a break
// drops). A world item's walk-over is 0x93f348(item, chara, 0x80): it needs the chara's vt+0x1e0, flags +0x92 bit 4 and bit 3
// clear and the latch +0x95 at 0, sets the latch and runs 0x93f7c0, which on a visitor sends request type 5 (flags 0x65, the walk
// kind bit 6) from 0x93f9b4 and leaves the latch set until the host's answer 0x227b08 clears it (a refusal) or the take empties it.
// Nothing else on a visitor ever clears the latch, and every early return of 0x93f348 / 0x93f7c0 after it is set leaves it set: an
// answer lost on the way (a tester log: the host's answer seq 9 came before seq 8, which was then dropped as a resend) or an early
// return, and the game never asks for that item again.
//
// The member's own game does the walk-over (project rule 6.7): its touch grid, touch shape and gates find the items, its 0x93f348 /
// 0x93f7c0 ask the host, the host's 0x218758 decides with its state of the item. This part keeps the game's latch from going stale:
// a latch still set kStale after the game took that item with it clear is cleared, so the game asks again. A refusal holds the item
// back kRetry (the game would ask again every frame), and after kTries refusals until its flags change or the player comes back to
// it. A copy of the walk-over's gates read from a tick of ours is no substitute: in tester logs its 0x3fc81c said no while the
// game's own walk-over was touching the items.
//
// Lines (tag "Co-op ground:", project rule 6.8): the game's walk-over reaching an item with its latch clear (item, flags, claim), a
// stale latch cleared, a refusal's hold and parking; a fallen item near the player the walk-over has not touched for kUntouched, with
// the walk-over loop's gate inputs; on the host every apply of a request (index, item, flags, the host's state of the item and the
// refusal 0x218758 would make); on a member every answer; every world item create 0x7ab170, fall 0x93e2f0 and state apply 0x947a88;
// the drop manager's spawn 0x74f7a0. The flood-prone ones share a per-second budget.
#include "core/pkp_coop_internal.h"
#include "core/pkp_coop_standing.h"
#include "core/pkp_guest.h"
#include "core/pkp_layout.h"

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <vector>

#include "nxrt/log.h"
#include "nxrt/qpc.h"

namespace nxrt::games::pkp::coop::ground {

namespace {

constexpr const char* kTag = "pkp";
// the world item pool
constexpr uint64_t kPoolOwner = 0x3561900;      // main + : -> the owner; + kPool the pool
constexpr uint64_t kPool = 0xb5760;
constexpr uint64_t kPoolItems = 0x8020;         // pool + : the entities, kStride each
constexpr uint64_t kPoolLive = 0xa8020;         // pool + : u64 per index, nonzero while that entity is alive
constexpr uint64_t kStride = 0xa0;
constexpr uint32_t kCount = 0x1000;
// an entity
constexpr uint64_t kObject = 0x60, kIndex = 0x80, kItem = 0x90, kFlags = 0x92, kClaim = 0x94, kLatch = 0x95;
constexpr uint16_t kFallen = 0x2, kInGrid = 0x4, kTaken = 0x8, kNoTouch = 0x10, kReplicated = 0x800;
constexpr uint16_t kItemMax = 0x11f7, kObjectMax = 0xfff;
constexpr uint16_t kWalkKind = 0x80;
// the request record (0x214974's): u32 index +0x264, u32 item word +0x26c (item in bits 0..12), u32 flags +0x274, u16 type +0x3b8
constexpr uint64_t kRecIndex = 0x264, kRecItem = 0x26c, kRecFlags = 0x274, kRecCount = 0x2ca, kRecType = 0x3b8;
constexpr uint32_t kRecWorldItem = 0x20, kRecWalk = 0x40, kRecClaim = 0x4;
constexpr uint32_t kStrictTypes = 0xa0000c00;   // 0x218758's "walk kind" test leaves these types out
// the pace
constexpr double kStale = 2.5;    // a latch no answer cleared this long after the take: released (an answer takes one round trip)
constexpr double kRetry = 2.5;    // a refused item is held back this long
constexpr uint8_t kTries = 3;     // refusals before an item is held back until its flags change or the player comes back
constexpr double kAway = 5.0;     // a walk-over touch this long after the last one: the player left the item and came back
constexpr uint32_t kLinesPerSecond = 40;
// the untouched-item line: a fallen item this near the player (flat) the game's walk-over has not touched this long
constexpr float kNear = 200.0f;
constexpr double kUntouched = 2.0, kWatchEvery = 1.0;
constexpr uint64_t kItemPos = 0x20;          // entity + : position vec4 (0x93f7c0 passes it to 0x940200)
// 0x3fb9e0's gate of its three walk-over loops (besides chara vt+0x200, vt+0x3e8, 0xbb808): chara vt+0x120 must be 0 and the byte
// +0x1ec1 0x28 or 0x26
constexpr uint64_t kVtLoopGate = 0x120, kMotionByte = 0x1ec1;

// This member's walk-over takes of one world item, keyed by what the item is (a slot reused is another item).
struct Take {
    uint16_t item = 0, object = 0;
    uint16_t parked_flags = 0;
    uint8_t refusals = 0;
    bool parked = false;
    uint32_t takes = 0, stale = 0;   // touches with the latch clear, stale latches released
    double taken_at = 0;   // when this part last let the game take it (0: not since the last answer)
    double hold_until = 0;
    double touched_at = 0;   // the game's last walk-over touch of it
    uint16_t said_flags = 0;   // the flags the untouched line was said with (0: not said)
};
struct State {
    std::vector<Take> takes;
    double budget_at = 0;
    uint32_t budget_used = 0, budget_dropped = 0;
    uint64_t touches = 0;
    double watch_at = 0;
};
State& st() {
    static State s;
    return s;
}

bool member_here() { return link::standing() == link::Standing::Member; }

uint64_t pool() {
    const uint64_t owner = guest::deref(base() + kPoolOwner);
    return owner ? owner + kPool : 0;
}
uint64_t entity(uint64_t p, uint32_t idx) { return p + kPoolItems + idx * kStride; }
bool pool_ok(uint64_t p) { return p && guest::ok(p + kPoolItems, kCount * kStride) && guest::ok(p + kPoolLive, kCount * 8); }
bool live(uint64_t p, uint32_t idx) { return idx < kCount && guest::rd<uint64_t>(p + kPoolLive + idx * 8); }

// A world item's item as 0x93f7c0 takes it: +0x90 when it is an item id, else its object (resolved by the game, 0x940480).
const char* item_text(uint64_t e, char* buf, size_t n) {
    const uint16_t item = guest::rd<uint16_t>(e + kItem), object = guest::rd<uint16_t>(e + kObject);
    if (static_cast<uint16_t>(item - 1) < kItemMax) std::snprintf(buf, n, "item %u", item);
    else if (static_cast<uint16_t>(object - 1) < kObjectMax) std::snprintf(buf, n, "object %u (item from its table row)", object);
    else std::snprintf(buf, n, "no item (item %u, object %u: 0x93f7c0 returns at once)", item, object);
    return buf;
}
const char* flags_text(uint16_t f, char* buf, size_t n) {
    std::snprintf(buf, n, "0x%04x%s%s%s%s%s", f, (f & kFallen) ? " fallen" : " not-fallen", (f & kInGrid) ? " in-touch-grid" : "",
                  (f & kTaken) ? " taken" : "", (f & kNoTouch) ? " no-touch" : "", (f & kReplicated) ? " replicated" : "");
    return buf;
}

// The flood-prone lines share kLinesPerSecond.
bool budget() {
    State& s = st();
    const double now = qpc::seconds();
    if (now - s.budget_at >= 1.0) {
        if (s.budget_dropped) NXLOG_I(kTag, "Co-op ground: %u more lines in one second not written", s.budget_dropped);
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

const char* role() { return link::is_authority() ? "host" : member_here() ? "member" : "solo"; }

Take& take_of(uint32_t idx, uint64_t e) {
    State& s = st();
    if (s.takes.size() != kCount) s.takes.assign(kCount, Take{});
    Take& t = s.takes[idx];
    const uint16_t item = guest::rd<uint16_t>(e + kItem), object = guest::rd<uint16_t>(e + kObject);
    if (t.item != item || t.object != object) {
        t = Take{};
        t.item = item;
        t.object = object;
    }
    return t;
}

}  // namespace

// A fallen item near the player that the game's walk-over has not touched for kUntouched: one line per item and flags state, with
// what 0x3fb9e0's gate reads, so a log says why the game did not take it.
void tick(::Ctx* c, bool) {
    State& s = st();
    if (!member_here()) {
        if (!s.takes.empty()) s.takes.clear();
        return;
    }
    const double now = qpc::seconds();
    if (!c || now - s.watch_at < kWatchEvery) return;
    s.watch_at = now;
    const uint64_t chara = local_player(), p = pool();
    if (!chara || !pool_ok(p)) return;
    if (s.takes.size() != kCount) s.takes.assign(kCount, Take{});
    const float mx = guest::rd<float>(chara + layout::kPosition), mz = guest::rd<float>(chara + layout::kPosition + 8);
    for (uint32_t idx = 0; idx < kCount; ++idx) {
        if (!live(p, idx)) continue;
        const uint64_t e = entity(p, idx);
        const uint16_t flags = guest::rd<uint16_t>(e + kFlags);
        if (!(flags & kFallen) || (flags & (kTaken | kNoTouch))) continue;
        const float dx = guest::rd<float>(e + kItemPos) - mx, dz = guest::rd<float>(e + kItemPos + 8) - mz;
        const float flat = std::sqrt(dx * dx + dz * dz);
        if (flat > kNear) continue;
        Take& t = take_of(idx, e);
        if ((t.touched_at > 0 && now - t.touched_at < kUntouched) || t.said_flags == flags || !budget()) continue;
        t.said_flags = flags;
        const uint64_t vt = guest::deref(chara);
        const uint64_t gate_fn = vt ? guest::deref(vt + kVtLoopGate) : 0;
        const uint32_t gate = gate_fn ? static_cast<uint32_t>(guest::call(c, gate_fn, chara)) : 0xffffffffu;
        char it[96], fl[96];
        NXLOG_I(kTag, "Co-op ground: world item #%u (%s, flags %s, claim %u, latch %u) %.0f units from the player, not touched by the "
                      "game's walk-over for %.0f s%s; its gate: chara vt+0x120 %u (0 needed), byte +0x1ec1 0x%x (0x26 or 0x28 needed)",
                idx, item_text(e, it, sizeof it), flags_text(flags, fl, sizeof fl), guest::rd<uint8_t>(e + kClaim),
                guest::rd<uint8_t>(e + kLatch), flat, t.touched_at > 0 ? now - t.touched_at : kUntouched,
                t.touched_at > 0 ? "" : " (never)", gate, guest::rd<uint8_t>(chara + kMotionByte));
    }
}

int on_touch(::Ctx* c) {
    if (!member_here() || static_cast<uint16_t>(c->x[2]) != kWalkKind) return 0;
    const uint64_t e = c->x[0];
    if (!guest::ok(e, kStride)) return 0;
    const uint32_t idx = guest::rd<uint32_t>(e + kIndex);
    if (idx >= kCount) return 0;
    State& s = st();
    ++s.touches;
    Take& t = take_of(idx, e);
    const double now = qpc::seconds();
    const double gap = t.touched_at > 0 ? now - t.touched_at : 0;
    t.touched_at = now;
    t.said_flags = 0;
    const uint16_t flags = guest::rd<uint16_t>(e + kFlags);
    const uint8_t latch = guest::rd<uint8_t>(e + kLatch);
    char it[96], fl[96];
    if (t.parked) {
        const bool changed = flags != t.parked_flags, away = gap > kAway;
        if (!changed && !away) return 1;
        t.parked = false;
        t.refusals = 0;
        if (budget())
            NXLOG_I(kTag, "Co-op ground: world item #%u (flags %s): %s: the game's walk-over may take it again", idx,
                    flags_text(flags, fl, sizeof fl), changed ? "its flags changed" : "the player came back to it");
    }
    if (now < t.hold_until) return 1;   // refused a moment ago: the game would ask again every frame
    if (latch) {
        // the game returns at once on a set latch; one this part did not see answered within kStale is stale
        if (t.taken_at == 0) t.taken_at = now;   // set before this part saw the item (a take of an earlier session or area)
        if (now - t.taken_at < kStale) return 0;
        guest::wr<uint8_t>(e + kLatch, 0);
        ++t.stale;
        t.taken_at = now;
        ++t.takes;
        NXLOG_I(kTag, "Co-op ground: world item #%u (%s, flags %s, claim %u): its walk-over latch was still set %.1f s after the take "
                      "with no answer (%u so far for it): cleared, the game's walk-over asks again", idx, item_text(e, it, sizeof it),
                flags_text(flags, fl, sizeof fl), guest::rd<uint8_t>(e + kClaim), kStale, t.stale);
        return 0;
    }
    t.taken_at = now;
    ++t.takes;
    if ((t.takes <= 3 || t.takes % 50 == 0) && budget())
        NXLOG_I(kTag, "Co-op ground: the game's walk-over reaches world item #%u (%s, flags %s, claim %u) with its latch clear, "
                      "%u times (%llu walk-over touches so far)", idx, item_text(e, it, sizeof it), flags_text(flags, fl, sizeof fl),
                guest::rd<uint8_t>(e + kClaim), t.takes, static_cast<unsigned long long>(s.touches));
    return 0;
}

int on_host_apply(::Ctx* c) {
    const uint64_t rec = c->x[2];
    if (!link::in_session() || !guest::ok(rec + kRecIndex, kRecType + 2 - kRecIndex)) return 0;
    const uint32_t idx = guest::rd<uint32_t>(rec + kRecIndex), word = guest::rd<uint32_t>(rec + kRecItem), fl = guest::rd<uint32_t>(rec + kRecFlags);
    const uint16_t type = guest::rd<uint16_t>(rec + kRecType), item = word & 0x1fff;
    const int16_t count = guest::rd<int16_t>(rec + kRecCount);
    if (!(fl & kRecWorldItem)) {
        if (budget())
            NXLOG_I(kTag, "Co-op ground: host applies request %u of slot %u: object #%u, item %u x%d, flags 0x%x (a placed object's take)",
                    type, static_cast<uint8_t>(c->x[1]), idx, item, count, fl);
        return 0;
    }
    const uint64_t p = pool();
    const char* why = nullptr;
    char buf[128], fl_text[96] = "-";
    uint8_t claim = 0xff, latch = 0;
    if (!pool_ok(p) || !live(p, idx)) {
        why = "no such world item here (gone): refused, the member's latch is cleared by the answer";
    } else {
        const uint64_t e = entity(p, idx);
        const uint16_t f = guest::rd<uint16_t>(e + kFlags), have = guest::rd<uint16_t>(e + kItem), object = guest::rd<uint16_t>(e + kObject);
        claim = guest::rd<uint8_t>(e + kClaim);
        latch = guest::rd<uint8_t>(e + kLatch);
        flags_text(f, fl_text, sizeof fl_text);
        const bool walk = (fl & kRecWalk) && (type > 0x1f || !((kStrictTypes >> (type & 0x1f)) & 1));
        const bool by_id = static_cast<uint16_t>(have - 1) < kItemMax;
        if (walk && !by_id && static_cast<uint16_t>(object - 1) >= kObjectMax) why = "the host's item has no item id: refused";
        else if (by_id && have != item) {
            std::snprintf(buf, sizeof buf, "the host's item is %u, not %u: refused", have, item);
            why = buf;
        } else if ((fl & kRecClaim) && claim != 0xff) {
            std::snprintf(buf, sizeof buf, "claimed already (claim %u): refused", claim);
            why = buf;
        }
    }
    NXLOG_I(kTag, "Co-op ground: host applies request %u of slot %u for world item #%u: item %u x%d, flags 0x%x; host's item: flags %s, "
                  "claim %u, latch %u: %s", type, static_cast<uint8_t>(c->x[1]), idx, item, count, fl, fl_text, claim, latch,
            why ? why : "taken unless the slot's bag is full (0x5bc67c)");
    return 0;
}

int on_answer(::Ctx* c) {
    const uint64_t rec = c->x[1];
    if (!member_here() || !guest::ok(rec + kRecIndex, kRecType + 2 - kRecIndex)) return 0;
    const uint32_t idx = guest::rd<uint32_t>(rec + kRecIndex), fl = guest::rd<uint32_t>(rec + kRecFlags);
    const bool ok = c->x[2] & 1;
    NXLOG_I(kTag, "Co-op ground: the host's answer to request %u for %s #%u (item %u, flags 0x%x): %s", guest::rd<uint16_t>(rec + kRecType),
            (fl & kRecWorldItem) ? "world item" : "object", idx, guest::rd<uint32_t>(rec + kRecItem) & 0x1fff, fl,
            ok ? "taken, the item goes into the bag" : "refused, the item's taken bit and latch are cleared");
    State& s = st();
    if (!(fl & kRecWorldItem) || idx >= s.takes.size()) return 0;
    Take& t = s.takes[idx];
    t.taken_at = 0;   // answered: the latch is the game's again
    if (ok) {
        t.refusals = 0;
        return 0;
    }
    const double now = qpc::seconds();
    t.hold_until = now + kRetry;
    if (++t.refusals < kTries) return 0;
    const uint64_t p = pool();
    if (pool_ok(p) && live(p, idx)) {
        t.parked = true;
        t.parked_flags = guest::rd<uint16_t>(entity(p, idx) + kFlags);
        char fl_text[96];
        NXLOG_I(kTag, "Co-op ground: world item #%u refused %u times (flags %s): not taken again until its flags change", idx, t.refusals,
                flags_text(t.parked_flags, fl_text, sizeof fl_text));
    }
    return 0;
}

int on_state(::Ctx* c) {
    if (!link::in_session() || !budget()) return 0;
    const uint32_t idx = static_cast<uint32_t>(c->x[1]);
    const uint8_t mask = guest::ok(c->x[3], 1) ? guest::rd<uint8_t>(c->x[3]) : 0;
    const uint64_t p = c->x[0];
    char fl[96] = "-";
    const bool here = pool_ok(p) && live(p, idx);
    if (here) flags_text(guest::rd<uint16_t>(entity(p, idx) + kFlags), fl, sizeof fl);
    NXLOG_I(kTag, "Co-op ground: %s applies world item #%u's update (mask 0x%x:%s%s); before: %s", role(), idx, mask,
            (mask & 1) ? " create" : "", (mask & 2) ? " state" : "", here ? fl : "no item in that slot");
    return 0;
}

int on_fall(::Ctx* c) {
    if (!link::in_session()) return 0;
    const uint64_t e = c->x[0];
    if (!guest::ok(e, kStride)) return 0;
    const uint32_t idx = guest::rd<uint32_t>(e + kIndex);
    if ((c->x[1] & 1) && member_here()) cropcut::on_fall(idx);
    if (!budget()) return 0;
    char it[96], fl[96];
    NXLOG_I(kTag, "Co-op ground: %s: world item #%u %s (%s, flags %s) from main+0x%llx", role(), idx,
            (c->x[1] & 1) ? "falls to the ground" : "is set back (not fallen)", item_text(e, it, sizeof it),
            flags_text(guest::rd<uint16_t>(e + kFlags), fl, sizeof fl), static_cast<unsigned long long>(c->x[30] - base()));
    return 0;
}

int on_create(::Ctx* c) {
    if (!link::in_session() || !budget()) return 0;
    const uint64_t desc = c->x[1];
    NXLOG_I(kTag, "Co-op ground: %s creates a world item (descriptor u16 %u) from main+0x%llx", role(),
            guest::ok(desc, 2) ? guest::rd<uint16_t>(desc) : 0, static_cast<unsigned long long>(c->x[30] - base()));
    return 0;
}

int on_drop_spawn(::Ctx* c) {
    if (!link::in_session() || !budget()) return 0;
    NXLOG_I(kTag, "Co-op ground: %s spawns a drop manager item (w1 0x%x, w2 0x%x, w3 0x%x, w6 0x%x) from main+0x%llx", role(),
            static_cast<uint32_t>(c->x[1]), static_cast<uint32_t>(c->x[2]), static_cast<uint32_t>(c->x[3]), static_cast<uint32_t>(c->x[6]),
            static_cast<unsigned long long>(c->x[30] - base()));
    return 0;
}

void reset() { st() = State{}; }

}  // namespace nxrt::games::pkp::coop::ground
