// SPDX-License-Identifier: GPL-3.0-or-later
// Camera aim: the highlighted cell or area of an ability, tool or held item is aimed where the camera looks, not where the character
// faces. [pkp] camera_aim (on by default; 0 turns it off), [pkp] camera_aim_reach (extra cells, default 0 = the game's own range).
//
// One aim, fed to the game as a stance. Camera aim casts one ray a frame (pkp_aim_ray.h: from the camera through the crosshair, the
// first solid cell near the character, in reach) and turns its target into a stance (pkp_aim_stance.h): where the character would stand
// and which way it would face so that the game's own targeting picks that cell. For the local player it answers the inputs each
// targeting path reads with that stance, and leaves the path itself alone, so each tool keeps its own rules (what it takes from its base
// cell, its shape and area, its validity):
//   target query 0x71002e19a0 (every ability, tool and held item asks it: Water Gun, Rototiller, Leafage, the placement collector and its
//     validator, the held item's preview): its position read (0x71002e19f8, x0 / x1, x28 = the character) and heading read (0x71002e1a14,
//     s0). Its placing flag (6th argument, kept in w27: 1 from the placement collector 0x710058aac0, the validator 0x710058b100 and the
//     held item 0x710040b9a0) chooses the Place stance (the empty cell on the side the player looks at), else the Query stance.
//     Not for the nearby-object interaction 0x71002f7340 (the A button's target keeps the game's forward cell; its return 0x71002f73a8).
//   swing preview 0x7100721e40 (Rock Smash, Cut and their upgrades): its heading (0x71007220dc, s9, x22 = the character) and position
//     (0x7100722260, x0 / x1) reads, the Swing stance. The live hit 0x71006d9b40 takes the preview's position (the character's +0x35c0,
//     set at the press); camera aim holds the press's view for the action (below), so the live hit is the preview's.
//   the row helper 0x71006f77b0 (the camera pitch band every targeting path asks for: the query, the swing shapes, the placement
//     collectors and previews): right after it wrapped the pitch (0x71006f7918, s5, x22 = the character), band 0 while there is a target,
//     as every stance stands with its feet on its base row.
// With no target (nothing solid in reach), the game's own pick stays, turned to the camera: the query's and the swing preview's heading
// becomes the camera's yaw; their position and the band stay the game's.
//
// When an ability's action really starts (0x710027e5d8 in StartAction, right before it records the action id: w28 = id, x19 = the action
// component) the character snaps to the aim's yaw (its copy, the movement controller's and, in the save-data mode, the save's), so the
// animation plays toward the target. The aim is held for the action (#535): the view it was taken from is kept at that start and every
// hook reads the kept one while the action runs (the action component's id, layout::kActionId, still that ability's); when the action ends
// (its id goes to 0, or another action starts) the live camera aims again.
//
// With the over-the-shoulder camera (pkp_shoulder_camera.cpp) the view is moved off the follow camera by an offset (pkp_view_offset.h): the
// ray starts at the eye plus that offset, parallel to the camera's own, so it still goes through the crosshair.
//
// [pkp] camera_aim_debug draws the ray, its cells and the stances over the picture (pkp_aim_debug.h).
//
// The game's own Joy-Con 2 mouse mode (character + 0xaa81, the Mouse mode key: pkp_mouse_mode.cpp) aims with its pointer: while it is on,
// every hook here leaves the game alone (follow_camera answers 0) and the game's mouse branches run with the pointer's ray.
#include "input/pkp_aim.h"
#include "input/pkp_aim_debug.h"
#include "input/pkp_aim_ray.h"
#include "input/pkp_aim_stance.h"
#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "core/pkp_settings.h"
#include "core/pkp_view_offset.h"

#include <cmath>
#include <cstring>

#include "nxrt/hooks.h"
#include "nxrt/log.h"
#include "nxrt/memory.h"

namespace nxrt::games::pkp {
namespace {

constexpr const char* kTag = "pkp";
constexpr uint64_t kQueryPos = 0x2e19f8;         // mid: the target query after its position read (x0 / x1 = position, x28 = character, w27 = placing)
constexpr uint64_t kQueryHeading = 0x2e1a14;     // mid: the target query after its heading read (s0 = heading, x28 = character, w27 = placing)
constexpr uint64_t kSwingHeading = 0x7220dc;     // mid: the swing preview after its heading load (s9 = heading, x22 = character)
constexpr uint64_t kSwingPos = 0x722260;         // mid: the swing preview after its position read (x0 / x1 = position, x22 = character)
constexpr uint64_t kPitchRead = 0x6f7918;        // mid: the row helper after the pitch wrap (s5 = pitch, x22 = character, s3 / s1 = band 0's edges)
constexpr uint64_t kQueryRowReturn = 0x2e1d78;   // the row helper's return into the target query
constexpr uint64_t kInteractReturn = 0x2f73a8;   // the target query's return into the nearby-object interaction 0x2f7340
constexpr uint64_t kActionStart = 0x27e5d8;      // mid: StartAction, the action really starts (w28 = action id, x19 = action component)
constexpr uint64_t kActionOwner = 0x978;         // action component: the character
using layout::kAction;
using layout::kActionId;
constexpr uint32_t kFirstAbility = 878, kLastAbility = 885;  // the abilities' actions (Leafage, Rototiller, Water Gun, swing tools)
// character heading (layout::kHeading), save heading: both kPlayerMode and kPlayerModeByte 0 = the heading lives in the save data
using layout::kHeading;
using layout::kSaveRoot;
using layout::kSaveHeading;
using layout::kPlayerMode;
using layout::kPlayerModeByte;
constexpr uint64_t kMoveTable = 0x356a778;       // qword: + 0x58 + slot * 8 = the movement component of a local slot
using layout::kController;                       // movement component: the controller; + kControllerYaw its heading (what the model and attacks use)
constexpr uint64_t kControllerYaw = 0x64;
using layout::kPosition;
using layout::kPlayerManager;
constexpr uint64_t kCameraManager = 0x3561948;   // qword: the camera manager
using layout::kManagerPlayer;
using layout::kMouseModeOn;
constexpr uint64_t kFollow = 0x10;               // camera manager + 0x10: the embedded follow camera of slot 0
constexpr uint64_t kActiveTable = 0xc58;         // + signed byte(manager + 0xcc8) * 8: the active camera pointer of slot 0
constexpr uint64_t kActiveIndex = 0xcc8;
constexpr uint64_t kLook = 0x50, kEye = 0x60;    // follow camera: look-at and eye (vec4)
constexpr uint64_t kLogs = 8;                    // target changes logged

using guest::rd;
using aim_ray::Aim;
using aim_ray::View;
using aim_stance::Stance;
using aim_stance::Use;

// The aim of the ability action that started last (hook_action_start), held while that action runs.
struct Held {
    uint64_t ch = 0;   // 0: nothing held
    uint16_t action = 0;
    View view;
};

struct State {
    uint64_t base = 0;
    Held held;
    uint64_t logged = 0;
    uint64_t logged_target = 0;
    aim_ray::Cell last_target{-1, -1, -1};
};
State g;

// The follow camera of the local player's character ch while it is the active one, else 0.
uint64_t follow_camera(uint64_t ch) {
    const uint64_t mgr = rd<uint64_t>(g.base + kPlayerManager);
    if (!mgr || ch != rd<uint64_t>(mgr + kManagerPlayer)) return 0;
    if (rd<uint8_t>(ch + kMouseModeOn)) return 0;   // the game's mouse mode aims with its pointer
    const uint64_t cm = rd<uint64_t>(g.base + kCameraManager);
    if (!cm || !mem::is_mapped(cm, kActiveIndex + 1)) return 0;
    const int8_t slot = rd<int8_t>(cm + kActiveIndex);
    if (slot < 0 || rd<uint64_t>(cm + kActiveTable + static_cast<uint64_t>(slot) * 8) != cm + kFollow) return 0;
    return cm + kFollow;
}

// The follow camera cam's view now. The crosshair is the view's centre: with the over-the-shoulder camera (pkp_view_offset.h) the view is
// moved off the follow camera's eye and look-at by an offset, so the ray starts there and runs parallel (zero offset: the camera's own eye).
View live_view(uint64_t cam) {
    const view_offset::Offset vo = view_offset::get(0);   // the follow camera is the first player's
    const float fx = rd<float>(cam + kEye), fy = rd<float>(cam + kEye + 4), fz = rd<float>(cam + kEye + 8);
    View v;
    v.eye[0] = fx + vo.x, v.eye[1] = fy + vo.y, v.eye[2] = fz + vo.z;
    v.dir[0] = rd<float>(cam + kLook) - fx, v.dir[1] = rd<float>(cam + kLook + 4) - fy, v.dir[2] = rd<float>(cam + kLook + 8) - fz;
    return v;
}

uint16_t action_id(uint64_t ch) {
    const uint64_t act = rd<uint64_t>(ch + kAction);
    return act ? rd<uint16_t>(act + kActionId) : 0;
}

// The view the local player's character ch aims with: the one held for the ability action it runs, else the follow camera's. False when
// ch is not the local player or the follow camera is not the active one.
bool aim_view(uint64_t ch, View& v) {
    const uint64_t cam = follow_camera(ch);
    if (!cam) return false;
    if (g.held.ch) {
        if (g.held.ch == ch && action_id(ch) == g.held.action) {
            v = g.held.view;
            return true;
        }
        g.held = {};   // that action ended
    }
    v = live_view(cam);
    return true;
}

// The aim of the local player's character ch, or null when ch is not the local player or the follow camera is not the active one.
const Aim* aim_of(uint64_t ch) {
    View v;
    if (!aim_view(ch, v)) return nullptr;
    const Aim& a = aim_ray::cast(v, ch);
    if (a.hit && g.logged_target < kLogs &&
        (a.cell.x != g.last_target.x || a.cell.y != g.last_target.y || a.cell.z != g.last_target.z)) {
        g.logged_target++;
        g.last_target = a.cell;
        NXLOG_I(kTag, "camera aim: target %d,%d,%d (%d cells out), adjacent %d,%d,%d%s", a.cell.x, a.cell.y, a.cell.z, a.h, a.side.x, a.side.y,
                a.side.z, a.adjacent ? "" : " (solid or outside the world: none)");
    }
    return &a;
}

// View v's yaw for character ch with aim a: the direction to the target when it is beside the character, else the camera's.
bool aim_yaw(const View& v, const Aim& a, uint64_t ch, float& yaw) {
    const float dx = v.dir[0], dz = v.dir[2];
    if (!(dx * dx + dz * dz > 1e-6f)) return false;
    yaw = std::atan2(dx, dz);
    if (a.hit && a.h > 0) {
        float c[3];
        aim_ray::centre(a.cell, c);
        yaw = std::atan2(c[0] - rd<float>(ch + kPosition), c[2] - rd<float>(ch + kPosition + 8));
    }
    return std::isfinite(yaw);
}

// The stance of the local player's character ch for use u, or false (not the local player, no target).
bool stance_of(uint64_t ch, Use u, Stance& st) {
    View v;
    if (!aim_view(ch, v)) return false;
    const Aim* a = aim_of(ch);
    if (!a || !aim_stance::of(*a, v, u, st)) return false;
    if (aim_debug::on()) {
        const int base[3] = {st.base.x, st.base.y, st.base.z}, stand[3] = {st.stand.x, st.stand.y, st.stand.z};
        aim_debug::stance(static_cast<aim_debug::Use>(u), base, stand, st.yaw);
    }
    return true;
}

// A heading read (s<reg>): the stance's (when asked for one), else the camera's yaw (no target: the game's pick, turned).
void feed_heading(::Ctx* c, unsigned reg, uint64_t ch, Use u, bool stance, const char* what) {
    View v;
    if (!aim_view(ch, v)) return;
    Stance st;
    float yaw;
    if (stance && stance_of(ch, u, st)) yaw = st.yaw;
    else if (!aim_yaw(v, aim_ray::cast(v, ch), ch, yaw)) return;
    if (g.logged < kLogs) {
        g.logged++;
        NXLOG_I(kTag, "camera aim: %s heading %.3f -> %.3f", what, static_cast<double>(c->v[reg].f[0]), static_cast<double>(yaw));
    }
    c->v[reg].f[0] = yaw;
}

// A position read (x0 = x | y << 32, x1 = z | w << 32: the vec4 the character's virtual +0x140 returns): the stance's.
void feed_position(::Ctx* c, uint64_t ch, Use u) {
    Stance st;
    if (!stance_of(ch, u, st)) return;
    uint32_t x, y, z;
    std::memcpy(&x, &st.pos[0], 4), std::memcpy(&y, &st.pos[1], 4), std::memcpy(&z, &st.pos[2], 4);
    c->x[0] = x | static_cast<uint64_t>(y) << 32;
    c->x[1] = z | (c->x[1] & 0xffffffff00000000ull);
}

bool interaction_query(uint64_t fp) { return rd<uint64_t>(fp + 8) - g.base == kInteractReturn; }
Use query_use(const ::Ctx* c) { return (c->x[27] & 1) ? Use::Place : Use::Query; }

int hook_query_pos(::Ctx* c, uint64_t, void*) {
    if (!interaction_query(c->x[29])) feed_position(c, c->x[28], query_use(c));
    return 0;
}
int hook_query_heading(::Ctx* c, uint64_t, void*) {
    feed_heading(c, 0, c->x[28], query_use(c), !interaction_query(c->x[29]), "query");
    return 0;
}
int hook_swing_heading(::Ctx* c, uint64_t, void*) {
    feed_heading(c, 9, c->x[22], Use::Swing, true, "swing preview");
    return 0;
}
int hook_swing_pos(::Ctx* c, uint64_t, void*) {
    feed_position(c, c->x[22], Use::Swing);
    return 0;
}

// The row helper sorted the camera pitch (s5) into a row band: with a target, the middle of band 0 (the feet row), the band every stance
// stands in. The interaction's query keeps the game's band (the helper returns into the query, which returns into the interaction).
int hook_pitch(::Ctx* c, uint64_t, void*) {
    const uint64_t fp = c->x[29];
    if (rd<uint64_t>(fp + 8) - g.base == kQueryRowReturn && interaction_query(rd<uint64_t>(fp))) return 0;
    const Aim* a = aim_of(c->x[22]);
    if (!a || !a->hit) return 0;
    c->v[5].f[0] = (c->v[3].f[0] + c->v[1].f[0]) * 0.5f;
    return 0;
}

// An ability's action really starts: its aim is held until it ends (aim_view) and the character turns to it. The game stores the id at
// kActionId with the next instruction, so the held aim is taken from the live camera here, not through aim_view.
int hook_action_start(::Ctx* c, uint64_t, void*) {
    const uint32_t id = static_cast<uint32_t>(c->x[28]) & 0xffff;
    if (id < kFirstAbility || id > kLastAbility) return 0;
    const uint64_t ch = rd<uint64_t>(c->x[19] + kActionOwner);
    if (!ch) return 0;
    const uint64_t cam = follow_camera(ch);
    if (!cam) return 0;
    g.held = {ch, static_cast<uint16_t>(id), live_view(cam)};
    float yaw;
    if (!aim_yaw(g.held.view, aim_ray::cast(g.held.view, ch), ch, yaw)) return 0;
    std::memcpy(reinterpret_cast<void*>(ch + kHeading), &yaw, sizeof yaw);
    const uint64_t moves = rd<uint64_t>(g.base + kMoveTable);
    const uint64_t move = moves ? rd<uint64_t>(moves + 0x58) : 0;  // ponytail: slot 0, the only player with a follow camera here
    if (move) std::memcpy(reinterpret_cast<void*>(move + kController + kControllerYaw), &yaw, sizeof yaw);
    const uint64_t save = rd<uint64_t>(g.base + kSaveRoot);
    const bool alt = rd<uint32_t>(ch + kPlayerMode) == 0 && rd<uint8_t>(ch + kPlayerModeByte) == 0;
    if (alt && save) std::memcpy(reinterpret_cast<void*>(save + kSaveHeading), &yaw, sizeof yaw);
    return 0;
}

void install(const FeatureInstall& in) {
    g = State{};
    g.base = in.base;
    if (!settings::get_bool(settings::Key::CameraAim)) {
        NXLOG_I(kTag, "camera aim: off");
        return;
    }
    const int extra = static_cast<int>(settings::get_int(settings::Key::CameraAimReach));
    aim_ray::configure(in.base, extra);
    in.hooks.add_mid(in.base + kQueryPos, &hook_query_pos);
    in.hooks.add_mid(in.base + kQueryHeading, &hook_query_heading);
    in.hooks.add_mid(in.base + kSwingHeading, &hook_swing_heading);
    in.hooks.add_mid(in.base + kSwingPos, &hook_swing_pos);
    in.hooks.add_mid(in.base + kPitchRead, &hook_pitch);
    in.hooks.add_mid(in.base + kActionStart, &hook_action_start);
    NXLOG_I(kTag, "camera aim: on (one ray a frame, fed as a stance), reach +%d cells", extra);
}

void game_frame(::Ctx*) { aim_ray::next_frame(); }

}  // namespace

const Feature kAimFeature = {.name = "aim", .install = &install, .game_frame = &game_frame};

}  // namespace nxrt::games::pkp
