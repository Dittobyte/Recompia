// SPDX-License-Identifier: GPL-3.0-or-later
// Camera aim's stance (pkp_aim.cpp): from the aim's target (pkp_aim_ray.h), where the character would stand and which way it would face
// so that the game's own targeting, unchanged, picks that target. Camera aim feeds the stance to the game's inputs (the position, heading
// and camera pitch band a targeting path reads), never rewrites its outputs, so every tool keeps its own rules: which cell it takes from
// its base cell, its shape and area, its validity.
//
// The game's targeting (vanilla, measured in the rig: modding-docs target/STANCE-RE.md): the base cell is the character's cell plus one
// cardinal step of its heading, its row the feet row plus the camera pitch band's offset (band 0 = the feet row). From there:
//   query tools (Water Gun, Leafage, Rototiller, held items) take a solid base itself (a wall: the block at that row) and drop from an
//     empty base to the ground under it (the floor in front);
//   held blocks are placed in an empty base;
//   swing tools (Rock Smash, Cut) put their shape on the base row and the row above, and break the upper cell when it is solid, else the
//     lower one.
// So the stance's base cell, for target T reached through its face n (the adjacent cell A = T + n):
//   Query: a side face: T. The top face: A (empty: the tool drops to T). The bottom face: T.
//   Place: A (needs A empty).
//   Swing: a side or bottom face: T - 1 row (T is the upper row). The top face: T (A above it is empty: T is the solid row).
// The stance stands one cell before the base cell, facing it: on the side the ray came from for a side face (heading -n), else on the
// camera's side (heading the camera's cardinal), with its feet on the base row and the pitch in band 0.
#pragma once
#include <cstdint>

#include "input/pkp_aim_ray.h"

namespace nxrt::games::pkp::aim_stance {

enum class Use : uint8_t { Query, Place, Swing, Count };

struct Stance {
    aim_ray::Cell base;     // the base cell the game will compute
    aim_ray::Cell stand;    // the cell the stance stands in (its feet row = base row)
    float pos[3] = {};      // world position: the stand cell's centre, on its floor
    float yaw = 0.f;        // heading: the cardinal from stand to base (atan2(x, z), the game's)
};

// The stance for use u of aim a seen with view v; false when a has no target (or, to place, no empty adjacent cell).
bool of(const aim_ray::Aim& a, const aim_ray::View& v, Use u, Stance& s);

}  // namespace nxrt::games::pkp::aim_stance
