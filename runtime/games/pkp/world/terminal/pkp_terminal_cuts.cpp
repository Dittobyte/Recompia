// SPDX-License-Identifier: GPL-3.0-or-later
// Terminal client: clean server-authoritative mutation-cut hooks (pkp_terminal_cuts.h).
#include "world/terminal/pkp_terminal_cuts.h"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <map>
#include <mutex>
#include <string>

#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "nxrt/log.h"
#include "world/client/pkp_world_apply.h"
#include "world/shared/pkp_world_placing.h"
#include "world/terminal/pkp_terminal_wall.h"

namespace nxrt::games::pkp::world::terminal::cuts {
namespace {

using proto::kTag;
namespace L = layout;

uint64_t g_base = 0;
std::mutex g_mu;
std::vector<proto::Intent> g_out;
std::vector<proto::CraftResult> g_crafts;
std::vector<proto::PartRemove> g_removes;
uint32_t g_seq = 0;
uint32_t g_menu_seq = 0;
uint32_t g_craft_seq = 0;
std::atomic<uint32_t> g_place_item{0};
std::atomic<bool> g_break_drop_due{false};
std::map<uint16_t, double> g_pickup_sent;

double now_s() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

bool is_server_apply() { return client::apply::applying() || wall::owner_write_active(); }

void queue(proto::Intent in) {
    std::lock_guard<std::mutex> lk(g_mu);
    in.seq = ++g_seq;
    g_out.push_back(std::move(in));
}

void queue_menu(proto::Intent in) {
    std::lock_guard<std::mutex> lk(g_mu);
    in.seq = kMenuSeqBase + ++g_menu_seq;
    g_out.push_back(std::move(in));
}

proto::Intent leaf_intent(::Ctx* c, proto::IntentType type) {
    proto::Intent in;
    in.type = type;
    for (int k = 0; k < 8; ++k) in.regs[k] = c->x[k];
    for (int k = 0; k < 7; ++k) in.stack[k] = guest::rd<uint64_t>(c->x[31] + 8 * k);
    return in;
}

int on_break(::Ctx* c, uint64_t, void*) {
    if (!g_base || is_server_apply()) return 0;
    g_break_drop_due.store(true, std::memory_order_relaxed);
    proto::Intent in = leaf_intent(c, proto::IntentType::Break);
    NXLOG_I(kTag, "cuts: break leaf (%d,%d,%d) -> server",
            static_cast<int>(static_cast<int32_t>(c->x[1])),
            static_cast<int>(static_cast<int32_t>(c->x[2])),
            static_cast<int>(static_cast<int32_t>(c->x[3])));
    queue(std::move(in));
    return 1;
}

int on_break_part(::Ctx* c, uint64_t, void*) {
    if (!g_base || is_server_apply()) return 0;
    const uint64_t skip = guest::ok(c->x[31] + 0x28, 1) ? guest::rd<uint8_t>(c->x[31] + 0x28) & 1 : 0;
    if (skip) return 0;
    proto::Intent in = leaf_intent(c, proto::IntentType::BreakPart);
    const uint64_t tool = c->x[5];
    in.has_tool = tool && guest::ok(tool, L::kBreakPartTool);
    if (in.has_tool) std::memcpy(in.tool, reinterpret_cast<const void*>(tool), L::kBreakPartTool);
    g_break_drop_due.store(true, std::memory_order_relaxed);
    NXLOG_I(kTag, "cuts: part break leaf (%d,%d,%d) -> server",
            static_cast<int>(static_cast<int32_t>(c->x[1])),
            static_cast<int>(static_cast<int32_t>(c->x[2])),
            static_cast<int>(static_cast<int32_t>(c->x[3])));
    queue(std::move(in));
    return 1;
}

int on_break_drop(::Ctx* c, uint64_t, void*) {
    if (!g_base || is_server_apply()) return 0;
    const bool due = g_break_drop_due.exchange(false, std::memory_order_relaxed);
    const uint64_t slot = c->x[1], at = c->x[2];
    const bool readable = guest::ok(slot, sizeof(proto::Intent{}.slot)) && guest::ok(at, 12);
    if (!due || !readable) return 1;
    proto::Intent in;
    in.type = proto::IntentType::BreakDrop;
    for (int k = 0; k < 8; ++k) in.regs[k] = c->x[k];
    std::memcpy(&in.regs[4], &c->v[0].f[0], sizeof(float));
    in.stack[0] = guest::rd<uint64_t>(c->x[31]);
    std::memcpy(in.slot, reinterpret_cast<const void*>(slot), sizeof in.slot);
    for (int k = 0; k < 3; ++k) in.at[k] = guest::rd<float>(at + 4 * k);
    NXLOG_I(kTag, "cuts: break drop item 0x%x at (%.1f,%.1f,%.1f) -> server",
            guest::rd<uint32_t>(slot + 8), in.at[0], in.at[1], in.at[2]);
    queue(std::move(in));
    return 1;
}

int on_place(::Ctx* c, uint64_t, void*) {
    const uint64_t stack = c->x[1];
    g_place_item.store(guest::ok(stack, 0x10) ? guest::rd<uint32_t>(stack + 8) & 0x7fffffff : 0, std::memory_order_relaxed);
    return 0;
}

int on_cell_writer(::Ctx* c, uint64_t, void*) {
    if (!g_base || is_server_apply()) return 0;
    const uint64_t lr = c->x[30];
    if (lr < g_base + L::kPlaceBlock || lr >= g_base + L::kPlaceBlockEnd) return 0;
    proto::Intent in;
    in.type = proto::IntentType::Place;
    in.cell[0] = static_cast<int16_t>(c->x[1]);
    in.cell[1] = static_cast<int16_t>(c->x[2]);
    in.cell[2] = static_cast<int16_t>(c->x[3]);
    in.block = static_cast<uint16_t>(c->x[4]);
    in.upper = static_cast<uint8_t>(c->x[5]);
    in.flag = static_cast<uint8_t>(c->x[7]);
    if (guest::ok(c->x[6], L::kPlaceRecordBytes)) std::memcpy(in.desc, reinterpret_cast<const void*>(c->x[6]), L::kPlaceRecordBytes);
    in.item = g_place_item.load(std::memory_order_relaxed);
    NXLOG_I(kTag, "cuts: place (%d,%d,%d) block 0x%x item 0x%x -> server",
            in.cell[0], in.cell[1], in.cell[2], in.block, in.item);
    queue(std::move(in));
    c->x[0] = 0;
    return 1;
}

int on_pickup(::Ctx* c, uint64_t, void*) {
    if (!g_base || is_server_apply()) return 0;
    const uint64_t entry = c->x[1];
    const int net = client::apply::net_of(entry);
    if (net < 0) return 1;
    const double t = now_s();
    {
        std::lock_guard<std::mutex> lk(g_mu);
        auto it = g_pickup_sent.find(static_cast<uint16_t>(net));
        if (it != g_pickup_sent.end() && t - it->second < kPickupRepeatSeconds) return 1;
        g_pickup_sent[static_cast<uint16_t>(net)] = t;
    }
    const uint64_t el = guest::ok(entry, 8) ? guest::rd<uint64_t>(entry) : 0;
    proto::Intent in;
    in.type = proto::IntentType::Pickup;
    in.net = static_cast<uint16_t>(net);
    in.item = guest::ok(el, L::kDropElemItem + 4) ? guest::rd<uint32_t>(el + L::kDropElemItem) & 0x7fffffff : 0;
    NXLOG_I(kTag, "cuts: pickup drop %d (item 0x%x) -> server", net, in.item);
    queue(std::move(in));
    return 1;
}

int on_bag_drop(::Ctx* c, uint64_t, void*) {
    if (!g_base || is_server_apply()) return 0;
    const uint64_t player = c->x[0];
    proto::Intent in;
    in.type = proto::IntentType::Drop;
    const uint8_t pad = guest::ok(player + L::kPlayerModeByte, 1) ? guest::rd<uint8_t>(player + L::kPlayerModeByte) : 0;
    in.count = static_cast<uint8_t>(c->x[1]);
    const uint64_t r = guest::deref(g_base + L::kSaveRoot);
    const uint16_t cursor = r && guest::ok(r + L::kSelectedSlot, 2) ? guest::rd<uint16_t>(r + L::kSelectedSlot) : 0;
    in.bar = static_cast<uint8_t>(cursor);
    const uint64_t slot = r ? guest::call(c, g_base + L::kBarSlotOf, r + L::kSaveCommon, pad, 0, 0, 0, guest::scratch(c)) : 0;
    in.item = guest::ok(slot, 0x10) ? guest::rd<uint32_t>(slot + 8) & 0x7fffffff : 0;
    NXLOG_I(kTag, "cuts: bag drop slot %u (item 0x%x x%u) -> server", in.bar, in.item, in.count);
    queue(std::move(in));
    c->x[0] = 0;
    return 1;
}

int on_part_add(::Ctx* c, uint64_t, void*) {
    if (!g_base || is_server_apply()) return 0;
    if (c->x[30] - g_base != L::kPartAddFromPlace) return 0;
    if (!guest::ok(c->x[1], L::kPartRecBytes)) return 0;
    proto::Intent in;
    in.type = proto::IntentType::AddPart;
    std::memcpy(in.part_rec, reinterpret_cast<const void*>(c->x[1]), sizeof in.part_rec);
    in.has_desc = c->x[3] && guest::ok(c->x[3], L::kPartDescBytes);
    if (in.has_desc) std::memcpy(in.part_desc, reinterpret_cast<const void*>(c->x[3]), sizeof in.part_desc);
    in.item = g_place_item.load(std::memory_order_relaxed);
    {
        std::lock_guard<std::mutex> lk(g_mu);
        in.removes.swap(g_removes);
    }
    NXLOG_I(kTag, "cuts: part add 0x%x -> server", in.part_rec[0] | (in.part_rec[1] << 8));
    queue(std::move(in));
    if (guest::ok(c->x[2], 1)) guest::wr<uint8_t>(c->x[2], 0);
    c->x[0] = 0;
    return 1;
}

int on_part_remove(::Ctx* c, uint64_t, void*) {
    if (!g_base || is_server_apply()) return 0;
    if (c->x[30] - g_base != L::kPartRemoveFromPlace) return 0;
    proto::PartRemove m;
    for (int k = 0; k < 3; ++k) m.cell[k] = static_cast<int16_t>(c->x[1 + k]);
    for (int k = 0; k < 4; ++k) m.regs[k] = c->x[4 + k];
    if (guest::ok(c->x[31], sizeof m.stack)) std::memcpy(m.stack, reinterpret_cast<const void*>(c->x[31]), sizeof m.stack);
    {
        std::lock_guard<std::mutex> lk(g_mu);
        if (g_removes.size() < proto::kMaxRemoves) g_removes.push_back(m);
    }
    c->x[0] = 0;
    return 1;
}

int on_part_pickup(::Ctx* c, uint64_t, void*) {
    if (!g_base || is_server_apply()) return 0;
    const uint64_t rec = c->x[0];
    proto::Intent in;
    in.type = proto::IntentType::PickUpPart;
    in.block = placing::part_id(guest::ok(rec, 0x10) ? rec : 0);
    if (!in.block || !placing::part_anchor(c, g_base, rec, in.cell)) return 0;
    NXLOG_I(kTag, "cuts: part pickup 0x%x at (%d,%d,%d) -> server", in.block, in.cell[0], in.cell[1], in.cell[2]);
    queue(std::move(in));
    c->x[0] = 0;
    return 1;
}

int on_player_place(::Ctx*, uint64_t, void*) {
    if (!g_base) return 0;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        g_removes.clear();
    }
    g_place_item.store(0, std::memory_order_relaxed);
    return 0;
}

int on_buy(::Ctx* c, uint64_t, void*) {
    if (!g_base) return 0;
    proto::Intent in;
    in.type = proto::IntentType::Buy;
    for (int k = 0; k < 4; ++k) in.menu[k] = static_cast<uint32_t>(c->x[k]);
    NXLOG_I(kTag, "cuts: shop buy entry %u x%u -> server", in.menu[1], in.menu[2]);
    queue_menu(std::move(in));
    c->x[0] = 1;
    return 1;
}

int on_claim(::Ctx* c, uint64_t, void*) {
    if (!g_base) return 0;
    proto::Intent in;
    in.type = proto::IntentType::Claim;
    in.menu[0] = static_cast<uint32_t>(c->x[1]);
    NXLOG_I(kTag, "cuts: challenge claim id %u -> server", in.menu[0]);
    queue_menu(std::move(in));
    c->x[0] = 0;
    return 1;
}

int on_craft_execute(::Ctx* c, uint64_t, void*) {
    if (!g_base) return 0;
    const uint32_t recipe_id = static_cast<uint32_t>(c->x[1] & 0xffffu);
    const uint32_t count = static_cast<uint32_t>(c->x[2]);
    if (recipe_id < 1 || recipe_id > L::kRecipeHistoryMax || count == 0) return 1;
    const uint16_t clamped = count > 999u ? 999u : static_cast<uint16_t>(count);
    uint32_t seq = 0;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        seq = ++g_craft_seq;
        g_crafts.push_back(proto::CraftResult{seq, static_cast<uint16_t>(recipe_id), clamped});
    }
    NXLOG_I(kTag, "cuts: craft recipe %u x%u (seq %u) -> server", recipe_id, static_cast<unsigned>(clamped), seq);
    return 1;
}

}  // namespace

void install(HookSet& hooks, uint64_t base) {
    g_base = base;
    hooks.add_entry(base + L::kBreakLeaf, &on_break);
    hooks.add_entry(base + L::kBreakPartLeaf, &on_break_part);
    hooks.add_entry(base + L::kBreakDrop, &on_break_drop);
    hooks.add_entry(base + L::kPlaceBlock, &on_place);
    hooks.add_entry(base + L::kCellWriter, &on_cell_writer);
    hooks.add_entry(base + L::kDropPickup, &on_pickup);
    hooks.add_entry(base + L::kBagDrop, &on_bag_drop);
    hooks.add_entry(base + L::kPartAdd, &on_part_add);
    hooks.add_entry(base + L::kPartRemove, &on_part_remove);
    hooks.add_entry(base + L::kPartPickUp, &on_part_pickup);
    hooks.add_entry(base + L::kPlayerPlace, &on_player_place);
    hooks.add_entry(base + L::kShopBuy, &on_buy);
    hooks.add_entry(base + L::kChallengeClaim, &on_claim);
    hooks.add_entry(base + L::kCraftExecute, &on_craft_execute);
    NXLOG_I(kTag, "cuts: native UI server-authoritative mutation hooks installed (break/place/pickup/drop/buy/claim/craft)");
}

void remove() {
    std::lock_guard<std::mutex> lk(g_mu);
    g_out.clear();
    g_crafts.clear();
    g_removes.clear();
    g_pickup_sent.clear();
    g_base = 0;
}

std::vector<proto::Intent> take_intents() {
    std::lock_guard<std::mutex> lk(g_mu);
    std::vector<proto::Intent> v;
    v.swap(g_out);
    return v;
}

std::vector<proto::CraftResult> take_crafts() {
    std::lock_guard<std::mutex> lk(g_mu);
    std::vector<proto::CraftResult> v;
    v.swap(g_crafts);
    return v;
}

}  // namespace nxrt::games::pkp::world::terminal::cuts
