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
#include "world/shared/pkp_world_net_codec.h"
#include "world/shared/pkp_world_players.h"
#include "world/terminal/pkp_terminal_activity.h"
#include "world/terminal/pkp_terminal_tunnel.h"
#include "world/terminal/pkp_terminal_tunnel_session.h"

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
    double free_s = 0;                      // Late: since when no window of the event has been up
    bool entry_settled = false;             // the session is open and what this arrival entered without it has been told, or there was nothing
    uint32_t entry_refused = 0;             // times it was not taken
    uint32_t entry_room = 0;                // the room asked for, until its answer
    double entry_s = 0;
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

bool runs_on() { return g.arrival == HomeArrival::Running || g.arrival == HomeArrival::Late; }

uint32_t room_step(uint64_t base) {
    const uint64_t rooms = guest::deref(base + L::kRoomMgr);
    return peek<uint32_t>(rooms ? rooms + L::kRoomSeq + L::kRoomSeqState : 0, ~0u);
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

void reset() {
    if (g.entry_room) NXLOG_W(kTag, "return home: the area is left before the server answered the entry into room %u", g.entry_room);
    g = {};
}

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
        if (!runs_on()) return;
        const uint64_t field = guest::deref(base + L::kFieldMgr);
        if (!field || !guest::ok(field + L::kRoomScan, L::kRoomScanSize)) return;
        guest::call(c, base + L::kRoomScanStep, field + L::kRoomScan);   // local player 0; w1 and w2 are 0 as in the world step
        ++g.scan_steps;
        g.scans += guest::rd<uint32_t>(field + L::kRoomScan + L::kRoomScanState) == L::kRoomScanDone;
    }
}

Turn turn(::Ctx* c, uint64_t base, uint64_t queue, uint64_t runner) {
    if (!runs_on()) return Turn::Go;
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
    if (g.arrival == HomeArrival::Late) {   // the hold is the event's until it ends
        if (guest::call(c, base + L::kWinUp, 0) & 1) g.free_s = t;
        const bool stuck = (runs || waits) && t - g.free_s > kStuckSeconds;
        if ((runs || waits) && !stuck) return Turn::Go;
        g.arrival = HomeArrival::Over;
        if (stuck)
            NXLOG_W(kTag, "return home: THE ARRIVAL EVENT IS STUCK, no window up for %.0f s (runner state %u asked %u event %u): the hold on the player is "
                          "taken away; last seen: %s", t - g.free_s, now, next, event, g.last.c_str());
        log_place(base, stuck ? "the hold is taken away" : "the late arrival event is over, the hold goes with it");
        return Turn::Ended;
    }
    const bool no_start = !g.ran && (late || !waits || t - g.ready_s > kStartSeconds);
    if (!no_start && !late && (runs || waits)) return Turn::Go;
    if (no_start) {
        NXLOG_W(kTag, "return home: THE ARRIVAL EVENT DID NOT START (runner state %u asked %u event %u, %u queued, own body %s): dropped, placed as for any "
                      "other arrival", now, next, event, queued(queue), client::own_player::body_ready() ? "ready" : "NOT ready");
        g.arrival = HomeArrival::None;
        return Turn::GaveUp;
    }
    if (runs || waits) {
        g.arrival = HomeArrival::Late;
        g.free_s = t;
        NXLOG_W(kTag, "return home: THE ARRIVAL EVENT STILL RUNS after %.0f s (runner state %u asked %u event %u): the player counts as placed, so that the "
                      "session opens, and stays held until the event ends; last seen: %s", kEndSeconds, now, next, event, g.last.c_str());
        log_place(base, "not waited for any longer");
        return Turn::Go;
    }
    g.arrival = HomeArrival::Over;
    log_place(base, "the arrival event is over");
    return Turn::Ended;
}

void watch(::Ctx* c, uint64_t base) {
    if constexpr (L::kRoomScanStep != 0) {
        if (!runs_on()) return;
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

// The bridge, and why: a visitor's game asks its host when it enters a room. This arrival can enter one before the session is there, and then the
// game takes itself for a solo game and counts the player in its own memory only. Leaving asks the host, which takes one off without a check.
// The game's enter function cannot be called again: it would enter a second time. So its request alone goes out, through its own sender.
// The answer does nothing to a player who is inside: the setter ignores it once the sequence is idle.
void tell_entry(::Ctx* c, uint64_t base) {
    if constexpr (L::kRoomCounts != 0) {
        const double t = qpc::seconds();
        if (g.entry_room && t - g.entry_s > kAnswerSeconds) {
            NXLOG_W(kTag, "return home: NO ANSWER to the entry into room %u for %.0f s: the server may not count this player there", g.entry_room,
                    t - g.entry_s);
            g.entry_room = 0;
        }
        // No return home brought the player here, or the tunnel takes nothing yet: then a leaving does not go out either, and the next frame
        // asks again. Once settled, the game itself asks for every entry.
        if (g.entry_settled || g.since_s == 0 || !tunnel::can_send()) return;
        const uint64_t world = guest::deref(base + L::kWorld), home = guest::deref(base + L::kHomeManager);
        const uint32_t step = room_step(base), inside = peek<uint32_t>(world ? world + L::kRoomInside : 0);
        const bool entering = step < L::kRoomSeqLeaving, leaving = !entering && step < L::kRoomSeqIdle;
        const uint32_t room = entering ? peek<uint32_t>(home ? home + L::kHomeRoom : 0) : leaving ? 0 : inside;
        if (!room || room > L::kRoomCountRooms) {
            g.entry_settled = true;
            NXLOG_I(kTag, "return home: no entry to tell the server (room %u, step %d)", inside, int(step));
            return;
        }
        net_codec::Message ask(c, base, L::kMsgHashReqRoom);
        if (!ask) {
            g.entry_settled = true;
            NXLOG_W(kTag, "return home: the entry into room %u could not be told to the server: no such message", room);
            return;
        }
        ask.enter_room(room, tunnel_session::member());
        const uint32_t before = tunnel::last_sent();
        guest::call(c, base + L::kSendToHost, ask.ptr(), 0, 0, 0, 0, guest::scratch(c, 0x400));
        const uint32_t seq = tunnel::last_sent();
        if (seq == before) {
            if (g.entry_refused++ == 0)
                NXLOG_W(kTag, "return home: the entry into room %u did not go out, asked again with the next frame", room);
            return;
        }
        g.entry_settled = true;
        g.entry_room = room;
        g.entry_s = t;
        NXLOG_I(kTag, "return home: the entry into room %u was made before the session: told to the server now (request %u, seat %u, step %d, %u tries "
                      "before)", room, seq, unsigned(tunnel_session::member()), int(step), g.entry_refused);
    }
}

void entry_answered(uint32_t room, bool granted, bool others) {
    if (!g.entry_room || room != g.entry_room) return;
    const double waited = qpc::seconds() - g.entry_s;
    g.entry_room = 0;
    if (granted) NXLOG_I(kTag, "return home: the server counts this player in room %u, after %.2f s (others inside: %d)", room, waited, int(others));
    else NXLOG_W(kTag, "return home: the server REFUSED the entry into room %u, after %.2f s: it does not count this player there", room, waited);
}

}  // namespace nxrt::games::pkp::world::terminal::return_home
