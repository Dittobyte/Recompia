// SPDX-License-Identifier: GPL-3.0-or-later
// Pokémon Pokopia, dedicated server (pkp_server.h): the feature. install gives the save its own identity, names the host, opens the log and
// starts the controller and the monitor thread; frame (main thread) notes whether the world and a menu show; game_frame (game thread) reads
// the session byte and the player's place ten times a second and runs the driver (pkp_server_drive.cpp). The monitor thread writes the
// health file, the stats line and ends a stuck process.
#include "server/pkp_server.h"
#include "server/pkp_server_drive.h"
#include "server/pkp_server_log.h"
#include "server/pkp_server_pad.h"
#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "core/pkp_save_files.h"
#include "core/pkp_save_uuid.h"
#include "core/pkp_settings.h"
#include "input/pkp_play.h"
#include "ui/pkp_menu.h"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <fstream>
#include <mutex>
#include <string>
#include <system_error>
#include <thread>

#include "nxrt/log.h"
#include "nxrt/services_api.h"
#include "nxrt/supervise.h"
#include "nxrt/text.h"

namespace nxrt::games::pkp {
namespace {

using settings::Key;
using Clock = std::chrono::steady_clock;
namespace ldnapi = services::ldnapi;

constexpr const char* kTag = "server";
constexpr const char* kIdentityFile = "server-identity.txt";   // in the save dir: the player UUID this server gave its save
constexpr auto kHealthEvery = std::chrono::seconds(10);
constexpr auto kNoFrames = std::chrono::minutes(2);
constexpr int kExitStuck = 3, kExitFrozen = 4;

struct Server {
    bool on = false;
    uint64_t base = 0;
    std::string health_path;
    int stats_s = 60;
    int stuck_min = 10;
    std::atomic<bool> world{false}, menu{false};    // main thread -> game thread
    std::atomic<uint64_t> frames{0};                // game frames since start
    std::atomic<int64_t> last_frame_ns{0};          // Clock of the last game frame
    std::mutex tick_mu;                             // the frame step runs on more than one guest thread: one sample at a time
    uint32_t sample = 0;
    // the driver's view for the monitor thread (written on the game thread)
    std::mutex mu;
    std::string phase = "boot";
    bool hosting = false;
    Clock::time_point idle_since{};
    uint8_t session = 0;
    // monitor thread
    std::thread monitor;
    std::mutex stop_mu;
    std::condition_variable stop_cv;
    bool stop = false;
};
Server& sv() {
    static Server s;
    return s;
}

int64_t ns(Clock::time_point t) { return std::chrono::duration_cast<std::chrono::nanoseconds>(t.time_since_epoch()).count(); }

// The save gets a player UUID of its own once: the UUID it was given is kept in kIdentityFile, and a save whose UUID is not that one (the
// first start, or a save copied over the server's) is given a new one.
void identity() {
    uint8_t cur[16];
    if (!save_uuid_read(cur)) {
        server_log::line("identity: no save yet (the game makes one; its player UUID is the game's own)");
        return;
    }
    const std::filesystem::path marker = save_files::save_dir() / kIdentityFile;
    std::string recorded;
    {
        std::ifstream in(marker);
        std::getline(in, recorded);
    }
    recorded = std::string(text::trim(recorded));
    const std::string now = save_uuid_text(cur);
    if (!recorded.empty() && recorded == now) {
        server_log::line("identity: the save's player UUID %s is this server's own", now.c_str());
        return;
    }
    uint8_t old_id[16], new_id[16];
    std::string why;
    if (!save_uuid_renew(old_id, new_id, &why)) {
        server_log::line("identity: the save keeps player UUID %s, it could not be given its own: %s", now.c_str(), why.c_str());
        return;
    }
    const std::string fresh = save_uuid_text(new_id);
    std::ofstream out(marker, std::ios::trunc);
    out << fresh << '\n';
    if (!out) NXLOG_W(kTag, "identity: %s cannot be written; the next start gives the save another UUID", save_files::u8(marker).c_str());
    server_log::line("identity: player UUID %s -> %s (%s)", save_uuid_text(old_id).c_str(), fresh.c_str(),
                     recorded.empty() ? "first start" : "the save is not the one this server had");
}

const char* kind_name(ldnapi::LinkEvent::Kind k) {
    using K = ldnapi::LinkEvent::Kind;
    switch (k) {
    case K::Joining: return "join attempt";
    case K::Refused: return "join refused";
    case K::Joined: return "joined";
    case K::Removed: return "removed";
    case K::Left: return "left";
    case K::GameRejected: return "removed by the game";
    case K::RoomOpen: return "relay room open";
    case K::RoomRefused: return "relay room refused";
    case K::RelayDown: return "relay link down";
    }
    return "?";
}

void on_link(const ldnapi::LinkEvent& e, void*) {
    char what[160];
    if (e.node >= 0) std::snprintf(what, sizeof what, " node %d \"%s\" from %s", e.node, e.name.c_str(), e.address.empty() ? "?" : e.address.c_str());
    else what[0] = 0;
    char code[24] = "";
    if (e.code) std::snprintf(code, sizeof code, " code 0x%x", e.code);
    server_log::line("link: %s%s%s%s%s", kind_name(e.kind), what, code, e.reason.empty() ? "" : ": ", e.reason.c_str());
}

bool parse_spot(const std::string& v, server_drive::Spot& out) {
    if (v.empty()) return true;
    float x, z, h;
    if (std::sscanf(v.c_str(), "%f %f %f", &x, &z, &h) != 3) return false;
    out = {true, x, z, h};
    return true;
}

void write_health(Server& s, Clock::time_point now) {
    if (s.health_path.empty()) return;
    std::string phase;
    bool hosting;
    uint8_t session;
    Clock::time_point idle;
    {
        std::lock_guard<std::mutex> lk(s.mu);
        phase = s.phase;
        hosting = s.hosting;
        session = s.session;
        idle = s.idle_since;
    }
    const ldnapi::LinkStats ls = ldnapi::link_stats();
    const auto idle_s = hosting ? 0 : std::chrono::duration_cast<std::chrono::seconds>(now - idle).count();
    const std::filesystem::path p = save_files::from_u8(s.health_path), tmp = save_files::from_u8(s.health_path + ".tmp");
    {
        std::ofstream out(tmp, std::ios::trunc);
        out << "time " << std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count() << '\n'
            << "state " << phase << '\n'
            << "hosting " << (hosting ? 1 : 0) << '\n'
            << "session " << static_cast<int>(session) << '\n'
            << "players " << ls.links << '\n'
            << "relay_room " << (ls.relay_room ? 1 : 0) << '\n'
            << "not_hosting_s " << idle_s << '\n'
            << "frames " << s.frames.load() << '\n';
        if (!out) return;
    }
    std::error_code ec;
    std::filesystem::rename(tmp, p, ec);   // whole files only: a reader never sees half of one
}

void monitor_loop() {
    Server& s = sv();
    const Clock::time_point t0 = Clock::now();
    Clock::time_point last_stats = t0, last_health{};
    uint64_t frames0 = 0;
    double cpu0 = supervise::usage().cpu_seconds;
    bool relay_seen = false;              // the relay has listed this host's room since start
    Clock::time_point relay_down_since = t0;
    for (;;) {
        {
            std::unique_lock<std::mutex> lk(s.stop_mu);
            if (s.stop_cv.wait_for(lk, std::chrono::seconds(1), [&] { return s.stop; })) return;
        }
        const Clock::time_point now = Clock::now();
        if (now - last_health >= kHealthEvery) {
            write_health(s, now);
            last_health = now;
        }
        if (s.stats_s > 0 && now - last_stats >= std::chrono::seconds(s.stats_s)) {
            const double secs = std::chrono::duration<double>(now - last_stats).count();
            const supervise::Usage u = supervise::usage();
            const uint64_t f = s.frames.load();
            const ldnapi::LinkStats ls = ldnapi::link_stats();
            bool hosting;
            {
                std::lock_guard<std::mutex> lk(s.mu);
                hosting = s.hosting;
            }
            server_log::line("stats: %s players %d, %.1f game frames/s, cpu %.0f%% (of one core), memory %.0f MB resident %.0f MB private, "
                             "datagrams in %llu out %llu, bytes in %llu out %llu, refused joins %llu%s",
                             hosting ? "hosting," : "not hosting,", ls.links, (f - frames0) / secs, (u.cpu_seconds - cpu0) / secs * 100.0,
                             u.working_set / 1048576.0, u.private_bytes / 1048576.0, static_cast<unsigned long long>(ls.datagrams_in),
                             static_cast<unsigned long long>(ls.datagrams_out), static_cast<unsigned long long>(ls.bytes_in),
                             static_cast<unsigned long long>(ls.bytes_out), static_cast<unsigned long long>(ls.refused_joins),
                             ls.relay_room ? ", relay room open" : "");
            frames0 = f;
            cpu0 = u.cpu_seconds;
            last_stats = now;
        }
        // The watchdog: the game thread stopped (a hang), or the driver cannot get to hosting.
        const int64_t lf = s.last_frame_ns.load();
        const Clock::time_point frame_at = lf ? Clock::time_point(std::chrono::nanoseconds(lf)) : t0;
        if (now - frame_at > kNoFrames) {
            server_log::line("watchdog: no game frame for %d s, ending (exit %d)", static_cast<int>(std::chrono::duration_cast<std::chrono::seconds>(kNoFrames).count()), kExitFrozen);
            server_log::close();
            supervise::give_up(kExitFrozen, "server: the game thread stopped");
        }
        bool hosting;
        Clock::time_point idle;
        std::string phase;
        {
            std::lock_guard<std::mutex> lk(s.mu);
            hosting = s.hosting;
            idle = s.idle_since;
            phase = s.phase;
        }
        if (!hosting && idle != Clock::time_point{} && now - idle > std::chrono::minutes(s.stuck_min)) {
            server_log::line("watchdog: not hosting for %d min (state %s), ending (exit %d)", s.stuck_min, phase.c_str(), kExitStuck);
            server_log::close();
            supervise::give_up(kExitStuck, "server: not hosting for server_stuck_minutes");
        }
        // Hosting through a relay that no longer lists the room (it closes a room after its age limit, and the co-op module's redials
        // can be refused): nobody on the internet finds it, so the same limit ends the process and the next start opens a new room.
        const ldnapi::LinkStats ls = ldnapi::link_stats();
        if (ls.relay_room) relay_seen = true;
        if (!hosting || !relay_seen || ls.relay_room) relay_down_since = now;
        else if (now - relay_down_since > std::chrono::minutes(s.stuck_min)) {
            server_log::line("watchdog: hosting, but the relay has not listed the room for %d min, ending (exit %d)", s.stuck_min, kExitStuck);
            server_log::close();
            supervise::give_up(kExitStuck, "server: the relay room stayed closed for server_stuck_minutes");
        }
    }
}

void install(const FeatureInstall& in) {
    Server& s = sv();
    if (!settings::get_bool(Key::Server)) return;
    s.on = true;
    s.base = in.base;
    server_log::open(settings::get_str(Key::ServerLog));
    server_log::line("dedicated server starting");
    identity();
    const std::string name = settings::get_str(Key::ServerName);
    ldnapi::set_host_name(name);
    server_log::line("host name \"%s\"", ldnapi::host_name().c_str());
    ldnapi::set_link_listener(&on_link, nullptr);
    server_drive::Spot spot;
    if (!parse_spot(settings::get_str(Key::ServerPcSpot), spot)) server_log::line("server_pc_spot is not \"x z heading\": the save's own place is used");
    s.health_path = settings::get_str(Key::ServerHealthFile);
    s.stats_s = static_cast<int>(settings::get_int(Key::ServerStatsSeconds));
    s.stuck_min = static_cast<int>(settings::get_int(Key::ServerStuckMinutes));
    if (!settings::get_bool(Key::MenuMouse) || !settings::get_bool(Key::MenuInGame))
        server_log::line("menu_mouse or menu_in_game is off: the server cannot see the game's menus and will not get to hosting");
    server_pad::start();
    server_drive::start(spot);
    {
        std::lock_guard<std::mutex> lk(s.mu);
        s.idle_since = Clock::now();
    }
    s.last_frame_ns = ns(Clock::now());
    s.stop = false;
    s.monitor = std::thread(&monitor_loop);
}

void remove() {
    Server& s = sv();
    if (!s.on) return;
    {
        std::lock_guard<std::mutex> lk(s.stop_mu);
        s.stop = true;
    }
    s.stop_cv.notify_all();
    if (s.monitor.joinable()) s.monitor.join();
    ldnapi::set_link_listener(nullptr, nullptr);
    server_pad::stop();
    server_log::line("dedicated server stopped");
    server_log::close();
    s.on = false;
}

void frame(bool in_game, double, play::GameFrame*) {
    Server& s = sv();
    if (!s.on) return;
    s.world.store(in_game && play_follow_live(), std::memory_order_relaxed);
    s.menu.store(menu_in_game_up(), std::memory_order_relaxed);
}

void game_frame(::Ctx*) {
    Server& s = sv();
    if (!s.on) return;
    const Clock::time_point now = Clock::now();
    s.frames.fetch_add(1, std::memory_order_relaxed);
    s.last_frame_ns.store(ns(now), std::memory_order_relaxed);
    std::unique_lock<std::mutex> tick(s.tick_mu, std::try_to_lock);
    if (!tick.owns_lock() || ++s.sample % 6) return;   // about ten times a second
    server_drive::Observed o;
    o.world = s.world.load(std::memory_order_relaxed);
    o.menu = s.menu.load(std::memory_order_relaxed);
    const uint64_t game = guest::rd<uint64_t>(s.base + layout::kGameState);
    if (game) {
        o.session = guest::rd<uint8_t>(game + layout::kStateSession);
        o.stage = guest::rd<uint8_t>(game + layout::kStateStage);
    }
    const uint64_t mgr = guest::rd<uint64_t>(s.base + layout::kPlayerManager);
    const uint64_t ch = mgr ? guest::rd<uint64_t>(mgr + layout::kManagerPlayer) : 0;
    if (ch) {
        const uint64_t save = guest::rd<uint64_t>(s.base + layout::kSaveRoot);
        const bool in_save = save && guest::rd<uint32_t>(ch + layout::kPlayerMode) == 0 && guest::rd<uint8_t>(ch + layout::kPlayerModeByte) == 0;
        const uint64_t pos = in_save ? save + layout::kSavePosition : ch + layout::kPosition;
        o.x = guest::rd<float>(pos);
        o.y = guest::rd<float>(pos + 4);
        o.z = guest::rd<float>(pos + 8);
        o.heading = guest::rd<float>(in_save ? save + layout::kSaveHeading : ch + layout::kHeading);
        o.have_pos = true;
    }
    server_drive::tick(o, now);
    std::lock_guard<std::mutex> lk(s.mu);
    s.phase = server_drive::phase();
    s.hosting = server_drive::hosting();
    s.idle_since = server_drive::idle_since();
    s.session = o.session;
}

void status_text(char* buf, size_t n) {
    Server& s = sv();
    if (!s.on || !n) return;
    std::lock_guard<std::mutex> lk(s.mu);
    std::snprintf(buf, n, "server %s", s.phase.c_str());
}

}  // namespace

const Feature kServerFeature = {
    .name = "server",
    .install = &install,
    .remove = &remove,
    .frame = &frame,
    .game_frame = &game_frame,
    .status_text = &status_text,
};

}  // namespace nxrt::games::pkp
