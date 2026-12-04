// SPDX-License-Identifier: GPL-3.0-or-later
// Game layer: seamless co-op, a member's Cut of a crop plant (RE: modding-docs coop-v2/GROUND-ITEMS-RE.md). A plant hit is the crop
// plant's vt+0x1f8, 0x803f58(plant, w1 hit kind): for kind 7 or 0x61..0x63 with a fruit linked it runs the drop 0x803698 (from
// 0x803ff4, return 0x803ffc). The drop's fall of each fruit (0x93e2f0), the world item's event 10 and the plant's kind-4 send
// (0x3f4344) run only on a process that is not a visitor (0x376c4) and the sends only on the host (0xa40bc); a visitor's own call only
// unlinks the fruits (plant +0x24/+0x28/+0x2c and the crop table rows become -1), and no request leaves it. In tester logs a
// member's cut was followed by the host's fall within one round trip in one session (how the host learned of it there is not
// mapped), and in another by no fall at all until a later dig of the plant (request 4) made the host remove it, 20 to 35 s on.
//
// Rebuilt our way (project rule 6.7): the member's game runs its own hit as always (the plant is cut here); the drop entry, when it
// comes from that hit, queues an intent (kind 13) with the plant's cell, the hit kind and the member's fruit indices. The authority
// finds its plant at that cell (the placed-object lookup 0x753200, the crop plant's class) and, when it still holds one of those
// fruits, runs the game's own hit on it, so its fruits fall, its events go out and every member gets the fall as an update. A plant
// the authority already cut holds none of them: done. The apply waits for the authority's world moment (in play, no autosave), so a
// host in a menu applies it when the menu closes. The pickup is the ground part's (pkp_coop_ground.cpp).
//
// Lines (tag "Co-op crop cut:", project rule 6.8): the member's drop (from where, the plant, its fruits, the intent); the authority's
// apply (the cell, what it found, its fruits before and after, the hit's answer); on the member, each cut fruit whose fall has not
// come back within kFallWait, and when it comes.
#include "core/pkp_coop_internal.h"
#include "core/pkp_coop_standing.h"
#include "core/pkp_guest.h"
#include "core/pkp_journal.h"
#include "core/pkp_layout.h"

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <vector>

#include "nxrt/log.h"
#include "nxrt/qpc.h"

namespace nxrt::games::pkp::coop::cropcut {

namespace {

constexpr const char* kTag = "pkp";
constexpr uint64_t kPlantClass = 0x3270a60;   // main +: the crop plant's vtable (slot 0x1f8 the hit 0x803f58, 0xe0 0x8035d4)
constexpr uint64_t kHit = 0x803f58;           // (plant, w1 hit kind) -> w0 1 when the hit was taken
constexpr uint64_t kFromHit = 0x803ffc;       // the return address of the hit's call of the drop 0x803698
// the plant: cell u32 x | y << 16 (+0x18), u16 z (+0x1c); fruit world item indices s32 (+0x24, +0x28, +0x2c, bit 31: none); its
// crop table index s32 +0x44; its "active" byte +0x4c (0x803f58 returns 0 at once when it is 0)
constexpr uint64_t kCellLo = 0x18, kCellHi = 0x1c, kFruits = 0x24, kPlantIndex = 0x44, kActive = 0x4c;
constexpr uint32_t kFruitCount = 3, kNoFruit = 0xffffffffu;
constexpr uint32_t kCellMaxXZ = 0x7ff, kCellMaxY = 0x7f;   // 0x803f58's own bounds of the cell
constexpr double kFallWait = 3.0;

bool hit_kind_ok(uint32_t k) { return k == 7 || (k >= 0x61 && k <= 0x63); }   // 0x803f58's kinds that drop the fruits

struct Watch {
    uint32_t fruit = 0;
    double at = 0;
    bool said = false;
};
struct State {
    std::vector<Watch> watch;   // a member's cut fruits whose fall has not come back yet
};
State& st() {
    static State s;
    return s;
}

void fruits_of(uint64_t plant, uint32_t out[kFruitCount]) {
    for (uint32_t i = 0; i < kFruitCount; ++i) out[i] = guest::rd<uint32_t>(plant + kFruits + 4 * i);
}

const char* fruits_text(const uint32_t f[kFruitCount], char* buf, size_t n) {
    std::snprintf(buf, n, "%d, %d, %d", static_cast<int32_t>(f[0]), static_cast<int32_t>(f[1]), static_cast<int32_t>(f[2]));
    return buf;
}

// The cell's x, y, z as the placed-object lookup takes them (pkp_coop_owner.cpp reads gimmick cells the same way).
void cell_xyz(uint32_t lo, uint16_t hi, uint32_t& x, uint32_t& y, uint32_t& z) {
    x = lo & 0xfff;
    y = (lo >> 16) & 0xff;
    z = hi & 0xfffu;
}

}  // namespace

int on_drop(::Ctx* c) {
    if (!link::in_session()) return 0;
    const uint64_t plant = c->x[0];
    if (!guest::ok(plant, kActive + 1)) return 0;
    const uint64_t from = c->x[30] - base();
    uint32_t fruits[kFruitCount];
    fruits_of(plant, fruits);
    char ft[64];
    const bool member = link::standing() == link::Standing::Member;
    const bool hit = from == kFromHit;
    const uint32_t kind = static_cast<uint8_t>(c->x[1]);
    NXLOG_I(kTag, "Co-op crop cut: %s: crop plant %d (class %s) drops its fruits (world items %s), from main+0x%llx%s",
            link::is_authority() ? "host" : member ? "member" : "solo", guest::rd<int32_t>(plant + kPlantIndex),
            guest::deref(plant) == base() + kPlantClass ? "crop plant" : "another", fruits_text(fruits, ft, sizeof ft),
            static_cast<unsigned long long>(from), hit ? journal::fmt(" (a hit of kind 0x%x)", kind).c_str() : "");
    if (!member || !hit) return 0;
    uint32_t words[kFruitCount];
    uint32_t linked = 0;
    for (uint32_t i = 0; i < kFruitCount; ++i) {
        words[i] = (fruits[i] >> 31) ? kNoFruit : fruits[i];
        if (words[i] != kNoFruit) ++linked;
    }
    if (!linked) return 0;   // 0x803f58 runs the drop only with a fruit linked; nothing to fall
    const uint32_t lo = guest::rd<uint32_t>(plant + kCellLo);
    const uint16_t hi = guest::rd<uint16_t>(plant + kCellHi);
    const uint32_t seq = intents::add_words(intents::Kind::CropCut, stage_here(), lo, hi | (kind << 16), words, kFruitCount);
    uint32_t x, y, z;
    cell_xyz(lo, hi, x, y, z);
    NXLOG_I(kTag, "Co-op crop cut: member: the plant at cell (%u, %u, %u) is cut here; its %u fruit(s) fall on the authority (intent "
                  "seq %u%s)", x, y, z, linked, seq, seq ? "" : ": not queued");
    const double now = qpc::seconds();
    for (uint32_t i = 0; i < kFruitCount; ++i)
        if (words[i] != kNoFruit) st().watch.push_back(Watch{words[i], now, false});
    return 0;
}

void on_fall(uint32_t fruit) {
    State& s = st();
    for (size_t i = 0; i < s.watch.size(); ++i) {
        if (s.watch[i].fruit != fruit) continue;
        const double late = qpc::seconds() - s.watch[i].at;
        if (s.watch[i].said || late > 1.0)
            NXLOG_I(kTag, "Co-op crop cut: member: cut fruit #%u fell here %.1f s after the cut (the authority's update)", fruit, late);
        s.watch.erase(s.watch.begin() + static_cast<std::ptrdiff_t>(i));
        return;
    }
}

void tick(::Ctx*, bool) {
    State& s = st();
    if (link::standing() != link::Standing::Member) {
        s.watch.clear();
        return;
    }
    const double now = qpc::seconds();
    for (size_t i = 0; i < s.watch.size();) {
        Watch& w = s.watch[i];
        if (!w.said && now - w.at >= kFallWait) {
            w.said = true;
            NXLOG_I(kTag, "Co-op crop cut: member: no fall of cut fruit #%u from the authority %.0f s after the cut (its intent waits, "
                          "or the authority's plant held other fruits)", w.fruit, kFallWait);
        }
        if (now - w.at >= 120.0) {   // forgotten: one line said already
            s.watch.erase(s.watch.begin() + static_cast<std::ptrdiff_t>(i));
            continue;
        }
        ++i;
    }
}

bool valid_intent(const intents::Intent& it) {
    if (it.kind != intents::Kind::CropCut || it.nwords != kFruitCount) return false;
    const uint32_t x = it.a & 0xffff, y = it.a >> 16, z = it.b & 0xffff, kind = it.b >> 16;
    if (x > kCellMaxXZ || y > kCellMaxY || z > kCellMaxXZ || !hit_kind_ok(kind)) return false;
    for (uint32_t i = 0; i < kFruitCount; ++i)
        if (it.words[i] != kNoFruit && it.words[i] >= 0x1000) return false;   // the world item pool's 0x1000 entities
    return true;
}

intents::Result apply_intent(::Ctx* c, const intents::Intent& it, bool) {
    using intents::Verdict;
    const uint32_t lo = it.a;
    const uint16_t hi = static_cast<uint16_t>(it.b);
    const uint32_t kind = it.b >> 16;
    uint32_t x, y, z;
    cell_xyz(lo, hi, x, y, z);
    const uint64_t map = guest::rd<uint64_t>(base() + layout::kPlacedObjects);
    if (!guest::ok(map, 8)) return {Verdict::Wait, 0, "no placed-object manager here"};
    const uint64_t plant = guest::call(c, base() + layout::kPlacedObjectAt, map, x, y, z);
    char want[64], before[64], after[64];
    std::snprintf(want, sizeof want, "%d, %d, %d", static_cast<int32_t>(it.words[0]), static_cast<int32_t>(it.words[1]),
                  static_cast<int32_t>(it.words[2]));
    if (!guest::ok(plant, kActive + 1) || guest::deref(plant) != base() + kPlantClass) {
        NXLOG_I(kTag, "Co-op crop cut: host: n%u's cut at cell (%u, %u, %u): %s here (the member's fruits %s)", it.origin, x, y, z,
                plant ? journal::fmt("the object there is not a crop plant (vtable main+0x%llx)",
                                     static_cast<unsigned long long>(guest::deref(plant) - base())).c_str()
                      : "no object at the cell",
                want);
        return {Verdict::NoTarget, 0, "no crop plant at the cell here"};
    }
    if (guest::rd<uint32_t>(plant + kCellLo) != lo || guest::rd<uint16_t>(plant + kCellHi) != hi)
        return {Verdict::NoTarget, 0, "the plant found is at another cell"};
    uint32_t mine[kFruitCount];
    fruits_of(plant, mine);
    fruits_text(mine, before, sizeof before);
    bool shared = false;
    for (uint32_t i = 0; i < kFruitCount; ++i)
        for (uint32_t j = 0; j < kFruitCount; ++j)
            if (!(mine[i] >> 31) && mine[i] == it.words[j]) shared = true;
    if (!shared) {
        NXLOG_I(kTag, "Co-op crop cut: host: n%u's cut of plant %d at cell (%u, %u, %u): this plant holds %s, none of the member's %s "
                      "(cut here already, or grown again): nothing to do", it.origin, guest::rd<int32_t>(plant + kPlantIndex), x, y, z,
                before, want);
        return {Verdict::Done, 0, "the plant here holds none of the cut fruits"};
    }
    const bool taken = guest::call(c, base() + kHit, plant, kind) & 1;
    fruits_of(plant, mine);
    fruits_text(mine, after, sizeof after);
    NXLOG_I(kTag, "Co-op crop cut: host: n%u's cut of plant %d at cell (%u, %u, %u), hit kind 0x%x, active %u: fruits %s -> %s, the "
                  "hit %s (the member's fruits %s)", it.origin, guest::rd<int32_t>(plant + kPlantIndex), x, y, z, kind,
            guest::rd<uint8_t>(plant + kActive), before, after, taken ? "taken" : "not taken", want);
    return taken ? intents::Result{Verdict::Applied, 0, "the plant's fruits fell here"}
                 : intents::Result{Verdict::Done, 0, "the game's hit took nothing here"};
}

void reset() { st() = State{}; }

}  // namespace nxrt::games::pkp::coop::cropcut
