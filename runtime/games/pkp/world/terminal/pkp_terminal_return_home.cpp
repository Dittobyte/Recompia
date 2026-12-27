// SPDX-License-Identifier: GPL-3.0-or-later
// Clean-room terminal client: the return home that ends in another area (pkp_terminal_return_home.h).
#include "world/terminal/pkp_terminal_return_home.h"

#include <cstdio>
#include <string>

#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "nxrt/log.h"
#include "nxrt/qpc.h"
#include "world/proto/pkp_world_proto.h"
#include "world/shared/pkp_world_players.h"
#include "world/terminal/pkp_terminal_activity.h"

namespace nxrt::games::pkp::world::terminal::return_home {
namespace {

namespace L = layout;
using client::own_player::HomeArrival;
using proto::kTag;

constexpr double kWatchSeconds = 5.0;

struct State {
    HomeArrival arrival = HomeArrival::None;
    bool ran = false;
    double since_s = 0, ready_s = 0;        // ready_s 0: the own body is not ready yet
    unsigned scan_steps = 0, scans = 0;     // the bridge below: steps taken, scans finished
    std::string last;                       // watch(): the last line without its running numbers
    double next_s = 0;
};
State g;

template <class T>
T peek(uint64_t at, T none = 0) {
    T v{};
    return at && guest::read(at, v) ? v : none;
}

uint32_t queued(uint64_t queue) {
    const uint32_t n = peek<uint32_t>(queue ? queue + L::kQueuePending : 0);
    return n <= L::kQueuePendingMax ? n : 0;
}

unsigned queued_event(uint64_t queue, uint32_t i) {   // 0: none
    const uint64_t node = guest::deref(queue + L::kQueuePendingList + uint64_t{i} * 8);
    const uint64_t record = node ? guest::deref(node + L::kQueueNodeRec) : 0;
    return record ? peek<uint16_t>(record + L::kQueueRecId) : 0;
}

unsigned waiting(uint64_t queue) {   // the home event that waits in the queue, 0: none
    for (uint32_t i = 0, n = queued(queue); i < n; ++i)
        if (const unsigned e = queued_event(queue, i); is_event(e)) return e;
    return 0;
}

unsigned session(uint64_t base) {
    const uint64_t gm = guest::deref(base + L::kGameState);
    return gm ? peek<uint8_t>(gm + L::kStateSession) : 0u;
}

void log_place(uint64_t base, const char* what) {
    float at[4] = {}, to[3] = {};
    if (const uint64_t own = players::in_slot(base, 0)) players::position(own, at);
    const uint64_t home = guest::deref(base + L::kHomeManager);
    if (home) guest::read(home + L::kHomePlace, to, sizeof to);
    NXLOG_I(kTag, "return home: %s after %.1f s: the player is at %.1f %.1f %.1f, the game's place is %.1f %.1f %.1f (in a building %u, room %u)", what,
            qpc::seconds() - g.since_s, at[0], at[1], at[2], to[0], to[1], to[2], home ? unsigned(peek<uint8_t>(home + L::kHomeInBuilding)) : 0u,
            home ? peek<uint32_t>(home + L::kHomeRoom) : 0u);
}

}  // namespace

void reset() { g = {}; }

HomeArrival arrival() { return g.arrival; }

bool is_event(unsigned event) { return event == L::kReturnHomeFallback || event == L::kReturnHomeBuilding; }

void first_frame(uint64_t base) {
    g = {};
    if constexpr (L::kRoomScanStep != 0) {
        const uint64_t gm = guest::deref(base + L::kGameState), root = guest::deref(base + L::kSaveRoot);
        if (!gm || !peek<uint8_t>(gm + L::kStateArriveHome)) return;
        const uint64_t queue = guest::deref(base + L::kEventQueue);
        const unsigned event = waiting(queue);
        const unsigned kind = root ? peek<uint16_t>(root + L::kHomeRecord) : 0u, building = root ? peek<uint32_t>(root + L::kHomeRecord + 4) : 0u;
        if (!event) {
            NXLOG_W(kTag, "return home: the game queued no arrival event of its own (%u queued, home record %u, building %u): placed as for any other "
                          "arrival", queued(queue), kind, building);
            return;
        }
        g.arrival = HomeArrival::Running;
        g.since_s = qpc::seconds();
        NXLOG_I(kTag, "return home: arrival event %u stays in the queue (home record %u, building %u, session bits 0x%02x); it starts with the own body",
                event, kind, building, session(base));
    }
}

// The bridge, and why: the game walks this scan in its world step. That step also holds the host's parts and runs here only once the session
// says this game is a visitor. The session waits until the player is placed, the player is placed when the arrival event is over, the event
// waits until the player is inside the building, and the entry waits for this scan. So the same function of the game is called here alone.
void scan_step(::Ctx* c, uint64_t base) {
    if constexpr (L::kRoomScanStep != 0) {
        if (g.arrival != HomeArrival::Running) return;
        const uint64_t field = guest::deref(base + L::kFieldMgr);
        if (!field || !guest::ok(field + L::kRoomScan, L::kRoomScanSize)) return;
        guest::call(c, base + L::kRoomScanStep, field + L::kRoomScan);   // local player 0; w1 and w2 are 0 as in the world step
        ++g.scan_steps;
        g.scans += guest::rd<uint32_t>(field + L::kRoomScan + L::kRoomScanState) == L::kRoomScanDone;
    }
}

Turn turn(uint64_t base, uint64_t queue, uint64_t runner) {
    if (g.arrival != HomeArrival::Running) return Turn::Go;
    const double t = qpc::seconds();
    const bool late = t - g.since_s > kEndSeconds;
    if (!g.ready_s && !late) {   // the body must not be made again under a running event
        if (!client::own_player::body_ready()) return Turn::Wait;
        g.ready_s = t;
        log_place(base, "the own body is ready, the arrival event may start");
        return Turn::Go;
    }
    const uint32_t now = guest::rd<uint32_t>(runner + L::kRunnerNow), next = guest::rd<uint32_t>(runner + L::kRunnerNext);
    const unsigned event = guest::rd<uint16_t>(runner + L::kRunnerEvent);
    const bool runs = (now < L::kRunnerIdleFrom || next < L::kRunnerIdleFrom) && is_event(event);
    if (runs && !g.ran) log_place(base, "the arrival event runs");
    g.ran = g.ran || runs;
    const bool waits = waiting(queue) != 0;
    const bool no_start = !g.ran && (late || !waits || t - g.ready_s > kStartSeconds);
    if (!no_start && !late && (runs || waits)) return Turn::Go;
    if (no_start) {
        NXLOG_W(kTag, "return home: THE ARRIVAL EVENT DID NOT START (runner state %u asked %u event %u, %u queued, own body %s): dropped, placed as for any "
                      "other arrival", now, next, event, queued(queue), client::own_player::body_ready() ? "ready" : "NOT ready");
        g.arrival = HomeArrival::None;
        return Turn::GaveUp;
    }
    g.arrival = HomeArrival::Over;
    if (runs || waits)
        NXLOG_W(kTag, "return home: THE ARRIVAL EVENT STILL RUNS after %.0f s (runner state %u asked %u event %u): the player counts as placed, so that the "
                      "session opens; last seen: %s", kEndSeconds, now, next, event, g.last.c_str());
    log_place(base, runs || waits ? "not waited for any longer" : "the arrival event is over");
    return Turn::Ended;
}

void watch(::Ctx* c, uint64_t base) {
    if constexpr (L::kRoomScanStep != 0) {
        if (g.arrival != HomeArrival::Running) return;
        const uint64_t rooms = guest::deref(base + L::kRoomMgr), field = guest::deref(base + L::kFieldMgr);
        const uint64_t home = guest::deref(base + L::kHomeManager), own = players::in_slot(base, 0);
        const uint64_t ground = guest::deref(guest::deref(base + L::kGotChunkMesh));
        const float mesh = peek<float>(ground ? ground + L::kWorldMeshProgress : 0, -1.0f);
        const bool out = (guest::call(c, base + L::kFadeIsOut, 0) & 1) != 0, busy = (guest::call(c, base + L::kFadeBusy, 0) & 1) != 0;
        char b[256];
        std::snprintf(b, sizeof b, "; room step %d, loading sign %u; ground %s; rooms wait %u, form request %u; session bits 0x%02x; own body %s; black %d fading %d",
                      rooms ? int(peek<uint32_t>(rooms + L::kRoomSeq + L::kRoomSeqState, ~0u)) : -1,
                      rooms ? unsigned(peek<uint8_t>(rooms + L::kRoomSeq + L::kRoomSeqSign)) : 0u, mesh < 0.5f ? "NOT ready" : "ready",
                      home ? unsigned(peek<uint8_t>(home + L::kHomeRoomsWait)) : 0u,
                      own ? unsigned(peek<uint8_t>(own + L::kFormRequest + L::kFormRequestWaits)) : 0u, session(base),
                      client::own_player::body_ready() ? "ready" : "not ready", int(out), int(busy));
        const std::string line = activity::own_events(base) + b;
        const double t = qpc::seconds();
        const bool same = line == g.last;
        if (same && t < g.next_s) return;
        g.last = line;
        g.next_s = t + kWatchSeconds;
        NXLOG_I(kTag, "return home: %.1f s%s: %s; surroundings: step %u, %u steps, %u scans done, island phase %u, mesh %.2f", t - g.since_s,
                same ? ", STILL" : "", line.c_str(), field ? peek<uint32_t>(field + L::kRoomScan + L::kRoomScanState) : 0u, g.scan_steps, g.scans,
                field ? peek<uint32_t>(field + L::kIslandPhase) : 0u, mesh);
    }
}

}  // namespace nxrt::games::pkp::world::terminal::return_home
