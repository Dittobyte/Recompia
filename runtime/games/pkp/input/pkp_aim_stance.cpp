// SPDX-License-Identifier: GPL-3.0-or-later
// Camera aim's stance (pkp_aim_stance.h).
#include "input/pkp_aim_stance.h"

#include <cmath>

namespace nxrt::games::pkp::aim_stance {

bool of(const aim_ray::Aim& a, const aim_ray::View& v, Use u, Stance& s) {
    if (!a.hit) return false;
    if (u == Use::Place && !a.adjacent) return false;
    const aim_ray::Cell& t = a.cell;
    const int nx = a.side.x - t.x, ny = a.side.y - t.y, nz = a.side.z - t.z;   // the face the ray came in through
    const bool top = ny > 0, bottom = ny < 0;
    aim_ray::Cell b = t;
    if (u == Use::Place) b = a.side;
    else if (u == Use::Query && top) b = a.side;
    else if (u == Use::Swing && !top) b.y = t.y - 1;
    // the approach: from the face's side for a side face, else from the camera's side (its cardinal)
    int fx, fz;
    if (top || bottom || (nx == 0 && nz == 0)) {
        const float dx = v.dir[0], dz = v.dir[2];
        if (!(dx * dx + dz * dz > 1e-6f)) return false;
        if (std::fabs(dx) > std::fabs(dz)) fx = dx > 0.f ? 1 : -1, fz = 0;
        else fx = 0, fz = dz > 0.f ? 1 : -1;
    } else {
        fx = -nx, fz = -nz;
    }
    s.base = b;
    s.stand = {b.x - fx, b.y, b.z - fz};
    float c[3];
    aim_ray::centre(s.stand, c);
    s.pos[0] = c[0];
    s.pos[1] = static_cast<float>(s.stand.y) * 100.f;   // on the floor: the feet row is the stand row
    s.pos[2] = c[2];
    s.yaw = std::atan2(static_cast<float>(fx), static_cast<float>(fz));
    return true;
}

}  // namespace nxrt::games::pkp::aim_stance
