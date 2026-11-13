// SPDX-License-Identifier: GPL-3.0-or-later
// Pokémon Pokopia, dedicated server: the hosting driver (pkp_server_drive.h). Every step waits for what the game shows before the next
// press, and every wait has a limit after which the driver backs out (B until the world shows with no menu) and starts that part again.
//   boot      not in the world: A every 2.5 s (title, save select, the new-day message); in the world under a menu: B, A after 4 Bs
//   walk      with server_pc_spot: short pulses of the stick toward the spot at walking speed, their direction corrected by where the
//             last one really moved the player (the camera turns the stick), then a tap toward the heading to face the PC
//   open_pc   A until one of the game's menus shows (the PC's)
//   link      the PC menu to Link Play, Invite Others to Visit, Local connection, no Link Code (kLinkSteps)
//   wait_host the host bit of the session byte within 30 s
//   hosting   until that bit clears: a drop, logged, then back out and host again
#include "server/pkp_server_drive.h"
#include "server/pkp_server_log.h"
#include "server/pkp_server_pad.h"

#include <cmath>
#include <cstddef>

#include "nxrt/input_source.h"
#include "nxrt/log.h"

namespace nxrt::games::pkp::server_drive {
namespace {

using std::chrono::milliseconds;
using std::chrono::seconds;

constexpr uint8_t kOnline = 1, kHost = 2, kVisitor = 4;   // layout::kSession* bits

enum class Phase { Boot, Walk, Face, OpenPc, Link, WaitHost, Hosting, BackOut };

const char* name(Phase p) {
    switch (p) {
    case Phase::Boot: return "boot";
    case Phase::Walk: return "walk";
    case Phase::Face: return "face";
    case Phase::OpenPc: return "open_pc";
    case Phase::Link: return "link";
    case Phase::WaitHost: return "wait_host";
    case Phase::Hosting: return "hosting";
    case Phase::BackOut: return "back_out";
    }
    return "?";
}

// From the PC's menu (its cursor on the first entry) to a hosted session: Link Play is right, right, down; Invite Others to Visit is the
// first entry of the Link Play menu; then Local connection, the confirmation, and No to the Link Code question.
struct Press {
    uint64_t buttons;
    int wait_ms;   // before the next step
};
constexpr uint64_t A = hid::btn(hid::kBtnA), Right = hid::btn(hid::kBtnRight), Down = hid::btn(hid::kBtnDown);
constexpr Press kLinkSteps[] = {
    {Right, 1200}, {Right, 1200}, {Down, 1200}, {A, 3500},   // PC menu -> Link Play
    {A, 3500},                                               // Invite Others to Visit
    {A, 3500},                                               // Local connection
    {A, 3500},                                               // the confirmation
    {Down, 1200}, {A, 3500},                                 // Link Code: No
};

struct Drive {
    Spot pc;
    Phase phase = Phase::Boot;
    Clock::time_point since{}, last_press{}, world_since{}, not_world_since{}, idle_since{};
    bool was_world = false;
    uint8_t session = 0xff;
    int presses = 0;       // in this phase
    size_t step = 0;       // kLinkSteps
    int attempts = 0;      // hosting attempts since the last success
    // walk
    bool moving = false;
    float from_x = 0, from_z = 0;
    float push_angle = 0;  // the stick angle of the last push
    float cam = 0;         // world angle minus stick angle, learned from the last push
    bool cam_known = false;
    bool hosting = false;
    uint32_t ticks = 0;
};
Drive& d() {
    static Drive s;
    return s;
}

void enter(Phase p, Clock::time_point now, const char* why) {
    Drive& s = d();
    if (s.phase != p) server_log::line("state %s -> %s (%s)", name(s.phase), name(p), why);
    server_pad::hold_stick(0, 0);
    s.phase = p;
    s.since = now;
    s.last_press = Clock::time_point{};
    s.presses = 0;
    s.step = 0;
    s.moving = false;
}

bool due(Clock::time_point now, int ms) {
    Drive& s = d();
    return server_pad::idle() && (s.last_press == Clock::time_point{} || now - s.last_press >= milliseconds(ms));
}

void press(uint64_t b, Clock::time_point now) {
    Drive& s = d();
    NXLOG_D("server", "drive %s: press 0x%llx", name(s.phase), static_cast<unsigned long long>(b));
    server_pad::press(b);
    s.last_press = now;
    ++s.presses;
}

float wrap(float a) {
    constexpr float kPi = 3.14159265f;
    while (a > kPi) a -= 2 * kPi;
    while (a < -kPi) a += 2 * kPi;
    return a;
}

// The world as a player would see it: in it, nothing over it, for 3 s.
bool settled(const Observed& o, Clock::time_point now) {
    Drive& s = d();
    return o.world && !o.menu && now - s.world_since >= seconds(3);
}

void after_settle(const Observed& o, Clock::time_point now) {
    Drive& s = d();
    if (o.have_pos)
        server_log::line("in the world at x %.1f y %.1f z %.1f heading %.2f (server_pc_spot \"%.1f %.1f %.2f\" stands here)", o.x, o.y, o.z,
                         o.heading, o.x, o.z, o.heading);
    if (s.pc.set && o.have_pos) enter(Phase::Walk, now, "to the PC");
    else enter(Phase::OpenPc, now, "at the PC");
}

// The stick turns with the camera, which the driver does not read: `cam` (world angle of a push minus the stick angle) starts from the
// follow camera's place after loading (facing the player: the opposite of the player's heading) and is corrected at every sample by
// where the player went since the last one. The stick is held at walking speed and steered at each sample, so the player never runs
// far past the spot.
constexpr float kWalkStick = 0.5f;     // stick deflection while far
constexpr float kNearStick = 0.3f;     // within kNear of the spot
constexpr float kNear = 40.f;
constexpr float kArrived = 10.f;       // world units from the spot

void walk(const Observed& o, Clock::time_point now) {
    Drive& s = d();
    if (!o.have_pos || now - s.since > seconds(60)) {
        server_pad::hold_stick(0, 0);
        enter(Phase::Face, now, o.have_pos ? "the spot not reached in 60 s" : "no position");
        return;
    }
    if (!s.cam_known) {
        s.cam = wrap(o.heading + 3.14159265f);
        s.cam_known = true;
    }
    if (s.moving) {   // where the last pulse went: correct the camera estimate halfway toward what it says
        const float mx = o.x - s.from_x, mz = o.z - s.from_z;
        if (std::hypot(mx, mz) > 3.f) s.cam = wrap(s.cam + 0.5f * wrap(std::atan2(mx, mz) - s.push_angle - s.cam));
    }
    const float dx = s.pc.x - o.x, dz = s.pc.z - o.z, dist = std::hypot(dx, dz);
    if (dist < kArrived) {
        server_pad::hold_stick(0, 0);
        enter(Phase::Face, now, "at the spot");
        return;
    }
    const float stick = wrap(std::atan2(dx, dz) - s.cam);
    const float mag = dist < kNear ? kNearStick : kWalkStick;
    s.from_x = o.x;
    s.from_z = o.z;
    s.push_angle = stick;
    s.moving = true;
    NXLOG_D("server", "drive walk: at %.1f %.1f, %.1f to go, stick %.2f rad (camera %.2f)", o.x, o.z, dist, stick, s.cam);
    server_pad::hold_stick(mag * std::sin(stick), mag * std::cos(stick));
}

// Turn on the spot: a tap of the stick too short to take a step turns the player toward it.
void face(const Observed& o, Clock::time_point now) {
    Drive& s = d();
    if (!s.pc.set || !o.have_pos || std::fabs(wrap(o.heading - s.pc.heading)) < 0.25f || s.presses >= 6) {
        enter(Phase::OpenPc, now, "facing the PC");
        return;
    }
    if (!due(now, 500)) return;
    const float stick = wrap(s.pc.heading - s.cam);
    NXLOG_D("server", "drive face: heading %.2f, want %.2f, stick %.2f rad", o.heading, s.pc.heading, stick);
    server_pad::stick(0.3f * std::sin(stick), 0.3f * std::cos(stick), 60);
    s.last_press = now;
    ++s.presses;
}

void back_out(const Observed& o, Clock::time_point now) {
    Drive& s = d();
    if (settled(o, now)) {
        after_settle(o, now);
        return;
    }
    if (!o.world) {
        if (now - s.since > seconds(20)) enter(Phase::Boot, now, "the world is gone");
        return;
    }
    if (o.menu && due(now, 1200)) press(s.presses % 5 == 4 ? A : hid::btn(hid::kBtnB), now);
}

}  // namespace

void start(const Spot& pc) {
    Drive& s = d();
    const Clock::time_point now = Clock::now();
    s = Drive{};
    s.pc = pc;
    s.since = s.idle_since = s.not_world_since = now;
    server_log::line("state boot (waiting for the title)");
}

void tick(const Observed& o, Clock::time_point now) {
    Drive& s = d();
    if (++s.ticks % 20 == 0)
        NXLOG_D("server", "drive %s: world %d menu %d session 0x%02x stage %u pos %.1f %.1f %.1f heading %.2f pad %s", name(s.phase), o.world ? 1 : 0,
                o.menu ? 1 : 0, o.session, o.stage, o.x, o.y, o.z, o.heading, server_pad::idle() ? "idle" : "busy");
    if (o.world != s.was_world) {
        s.was_world = o.world;
        (o.world ? s.world_since : s.not_world_since) = now;
    }
    if (o.menu) s.world_since = now;   // settled() counts the world with nothing over it
    if (o.session != s.session) {
        server_log::line("session %s%s%s%s (0x%02x)", o.session ? "" : "offline", (o.session & kOnline) ? "online " : "",
                         (o.session & kHost) ? "host " : "", (o.session & kVisitor) ? "visitor" : "", o.session);
        s.session = o.session;
    }
    const bool host = (o.session & kHost) != 0;
    if (host != s.hosting) {
        s.hosting = host;
        if (!host) s.idle_since = now;
    }

    // Back on the title or loading (an error that ended the session, a crash dialog): start over from boot.
    if (s.phase != Phase::Boot && !o.world && now - s.not_world_since > seconds(60)) enter(Phase::Boot, now, "out of the world for 60 s");

    switch (s.phase) {
    case Phase::Boot:
        if (settled(o, now)) {
            s.cam_known = false;   // just loaded: the camera is where loading puts it
            after_settle(o, now);
        } else if (!o.world) {
            if (due(now, 2500)) press(A, now);
        } else if (o.menu && due(now, 1500)) {
            press(s.presses % 5 == 4 ? A : hid::btn(hid::kBtnB), now);
        }
        break;
    case Phase::Walk: walk(o, now); break;
    case Phase::Face: face(o, now); break;
    case Phase::OpenPc:
        if (o.menu && now - s.last_press > milliseconds(1500)) {
            enter(Phase::Link, now, "the PC menu is up");
        } else if (s.presses >= 4) {
            if (due(now, 3000)) {
                ++s.attempts;
                enter(Phase::BackOut, now, "no PC menu after 4 presses of A");
            }
        } else if (!o.menu && due(now, 2500)) {
            press(A, now);
        }
        break;
    case Phase::Link:
        if (host) {
            enter(Phase::Hosting, now, "the host bit is set");
        } else if (s.step < sizeof kLinkSteps / sizeof kLinkSteps[0]) {
            const int wait = s.step ? kLinkSteps[s.step - 1].wait_ms : 0;
            if (due(now, wait)) {
                press(kLinkSteps[s.step].buttons, now);
                ++s.step;
            }
        } else {
            enter(Phase::WaitHost, now, "the menus are through");
        }
        break;
    case Phase::WaitHost:
        if (host) enter(Phase::Hosting, now, "the host bit is set");
        else if (now - s.since > seconds(30)) {
            ++s.attempts;
            enter(Phase::BackOut, now, "no host bit 30 s after the menus");
        }
        break;
    case Phase::Hosting:
        if (s.attempts) {
            server_log::line("hosting after %d failed attempt(s)", s.attempts);
            s.attempts = 0;
        }
        if (!host) enter(Phase::BackOut, now, "the session ended");
        break;
    case Phase::BackOut: back_out(o, now); break;
    }
}

bool hosting() { return d().hosting; }
Clock::time_point idle_since() { return d().idle_since; }
const char* phase() { return name(d().phase); }

}  // namespace nxrt::games::pkp::server_drive
