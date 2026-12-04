// SPDX-License-Identifier: GPL-3.0-or-later
// Game layer: the placed-object map, walked once for every part that needs every placed object (RE: modding-docs
// coop-v2/GIMMICK-BUSY-RE.md). [main + layout::kPlacedObjects] + kMapRoot is a libc++ std::map keyed by the packed cell (u64, +0x20):
// the end node, whose left (+0) is the root; each node has +0 left, +8 right, +0x20 the key, +0x28 the object (0x753200 walks it).
#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

#include "core/pkp_guest.h"
#include "core/pkp_layout.h"

namespace nxrt::games::pkp::placed {

constexpr uint64_t kMapRoot = 0x46d0;
constexpr uint64_t kNodeLeft = 0, kNodeRight = 8, kNodeKey = 0x20, kNodeObject = 0x28;
constexpr size_t kMaxNodes = 0x10000;   // a walk that long is a broken tree, not a world

// Calls fn(node, object) for every readable node (object may be 0). Returns the nodes visited, or -1 when the map is not there.
template <class Fn>
long for_each(uint64_t main_base, Fn&& fn) {
    const uint64_t mgr = guest::deref(main_base + layout::kPlacedObjects);
    if (!mgr || !guest::ok(mgr + kMapRoot, 8)) return -1;
    std::vector<uint64_t> todo;
    if (const uint64_t root = guest::rd<uint64_t>(mgr + kMapRoot)) todo.push_back(root);
    long nodes = 0;
    while (!todo.empty() && static_cast<size_t>(nodes) < kMaxNodes) {
        const uint64_t node = todo.back();
        todo.pop_back();
        if (!guest::ok(node, kNodeObject + 8)) continue;
        ++nodes;
        if (const uint64_t l = guest::rd<uint64_t>(node + kNodeLeft)) todo.push_back(l);
        if (const uint64_t r = guest::rd<uint64_t>(node + kNodeRight)) todo.push_back(r);
        fn(node, guest::rd<uint64_t>(node + kNodeObject));
    }
    return nodes;
}

}  // namespace nxrt::games::pkp::placed
