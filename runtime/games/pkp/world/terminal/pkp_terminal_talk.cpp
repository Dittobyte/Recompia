// SPDX-License-Identifier: GPL-3.0-or-later
// Terminal client: native Pokopia Message & Choice window driver for server-run talks (pkp_terminal_talk.h).
#include "world/terminal/pkp_terminal_talk.h"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <deque>
#include <mutex>
#include <string>

#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "nxrt/log.h"
#include "nxrt/notices.h"
#include "world/shared/pkp_world_players.h"
#include "world/shared/pkp_world_residents.h"
#include "world/terminal/pkp_terminal_talk_text.h"

namespace nxrt::games::pkp::world::terminal::talk {
namespace {

using proto::kTag;
namespace L = layout;
constexpr const char* kNotice = "world-talk";
constexpr double kNoticeSeconds = 6.0;
constexpr uint64_t kScreen = 0;

enum class Wait : uint8_t { None, Advance, Choice };

uint64_t g_base = 0;
std::mutex g_mu;
std::deque<proto::Present> g_in;
std::vector<proto::Intent> g_intents;
std::vector<proto::Answer> g_answers;
uint32_t g_seq = 0;

std::deque<proto::Present> g_todo;
uint32_t g_talk = 0;
uint16_t g_chara = 0;
bool g_asking = false, g_queued = false;
double g_ask_s = 0;
Wait g_wait = Wait::None;
uint32_t g_wait_seq = 0;
bool g_wait_timed = false, g_seen_showing = false;
double g_wait_s = 0;
constexpr double kShowSeconds = 2.0;
uint64_t g_swallowed = 0, g_not_resident = 0;

double now_s() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

uint64_t win(::Ctx* c, uint64_t fn, uint64_t a1 = 0, uint64_t sp = 0) { return guest::call(c, g_base + fn, kScreen, a1, 0, 0, 0, sp); }

void send_answer(proto::Answer a) {
    a.talk = g_talk;
    std::lock_guard<std::mutex> lk(g_mu);
    g_answers.push_back(std::move(a));
}

int on_talk_start(::Ctx* c, uint64_t, void*) {
    if (!g_base) return 0;
    if (c->x[30] != g_base + L::kTalkStartFromPress) return 0;
    c->x[0] = 0;
    if (g_talk || g_asking) {
        if (++g_swallowed <= 5 || g_swallowed % 50 == 0)
            NXLOG_I(kTag, "talk: A press while talk %u active: swallowed (%llu)", g_talk, static_cast<unsigned long long>(g_swallowed));
        return 1;
    }
    const uint16_t id = guest::ok(c->x[2], 2) ? guest::rd<uint16_t>(c->x[2]) : 0;
    const uint64_t actor = residents::actor_by_id(g_base, id);
    const uint32_t chara = residents::chara_of(g_base, actor);
    if (chara >= L::kCharaCount) {
        if (++g_not_resident <= 5 || g_not_resident % 50 == 0)
            NXLOG_I(kTag, "talk: A press at non-resident actor 0x%x (skipped)", id);
        return 1;
    }
    request_talk(static_cast<uint16_t>(chara), id);
    return 1;
}

void face(::Ctx* c, uint16_t chara) {
    const uint64_t own = players::in_slot(g_base, 0), a = residents::actor_of(g_base, chara);
    float p[4] = {}, q[4] = {};
    if (!a || !players::position(own, p)) return;
    std::memcpy(q, reinterpret_cast<const void*>(a + L::kPosition), sizeof q);
    players::set_heading(c, own, std::atan2(q[0] - p[0], q[2] - p[2]));
}

uint64_t put_message(::Ctx* c, const proto::Present& p, uint64_t* sp) {
    *sp = guest::scratch(c, 0x1800);
    const uint64_t m = *sp + 0x10;
    std::memset(reinterpret_cast<void*>(m), 0, proto::kMessageBytes);
    std::memcpy(reinterpret_cast<void*>(m), p.msg.data(), p.msg.size() < proto::kMessageBytes ? p.msg.size() : proto::kMessageBytes);
    const uint64_t off = guest::rd<uint64_t>(m + proto::kMessageArgsPtr);
    guest::wr<uint64_t>(m + proto::kMessageArgsPtr, off && off < proto::kMessageBytes ? m + off : 0);
    return m;
}

bool apply_message(::Ctx* c, const proto::Present& p) {
    uint64_t sp = 0;
    const uint64_t m = put_message(c, p, &sp);
    const char* how = nullptr;
    if (p.mode == 2) {
        guest::call_nf<4, 1>(c, g_base + L::kWinOpenTimed, {kScreen, m, 1, 1}, {L::kWinTimedSeconds}, nullptr, sp);
        how = "timed window";
    } else if (p.mode == 0 && (win(c, L::kWinCanOpen, 0, sp) & 1)) {
        win(c, L::kWinOpen, m, sp);
        how = "new window";
    } else if (win(c, L::kWinCanNext, m, sp) & 1) {
        win(c, L::kWinNext, m, sp);
        how = "next text";
    } else if (p.mode == 1 && (win(c, L::kWinCanOpen, 0, sp) & 1)) {
        win(c, L::kWinOpen, m, sp);
        how = "new window";
    }
    if (!how) return false;
    g_wait = Wait::Advance;
    g_wait_seq = p.seq;
    g_wait_timed = p.mode == 2;
    g_seen_showing = false;
    g_wait_s = now_s();
    NXLOG_I(kTag, "talk: talk %u message %u shown on native window (%s): kind 0x%x id 0x%x",
            p.talk, p.seq, how, guest::rd<uint32_t>(m), guest::rd<uint16_t>(m + 8));
    return true;
}

bool apply_choices(::Ctx* c, const proto::Present& p) {
    const uint64_t sp = guest::scratch(c, 0x1800);
    const uint64_t list = sp + 0x10;
    std::memset(reinterpret_cast<void*>(list), 0, proto::kChoiceListBytes);
    guest::call(c, g_base + L::kChoiceListInit, list, 0, 0, 0, 0, sp);
    for (size_t i = 0; i < p.choice_ids.size(); ++i) {
        guest::wr<uint32_t>(list + i * proto::kChoiceEntry + proto::kChoiceKind, p.choice_kinds[i]);
        guest::wr<uint16_t>(list + i * proto::kChoiceEntry + proto::kChoiceId, p.choice_ids[i]);
        guest::wr<uint32_t>(list + L::kChoiceIds + 4 * i, p.choice_ids[i]);
    }
    std::memcpy(reinterpret_cast<void*>(list + proto::kChoiceTailAt), p.choice_tail, sizeof p.choice_tail);
    if (!(win(c, L::kWinChoices, list, sp) & 1)) {
        NXLOG_W(kTag, "talk: talk %u choices %u: native window refused list (%zu entries)", p.talk, p.seq, p.choice_ids.size());
        return true;
    }
    win(c, L::kWinChoiceArg, p.value, sp);
    g_wait = Wait::Choice;
    g_wait_seq = p.seq;
    g_wait_s = now_s();
    NXLOG_I(kTag, "talk: talk %u choices %u shown on native window (%zu options)", p.talk, p.seq, p.choice_ids.size());
    return true;
}

void close_window(::Ctx* c, uint8_t mode, const char* why) {
    if (!(win(c, L::kWinUp) & 1)) return;
    if (mode == 1) win(c, L::kWinCloseStyle);
    else if (win(c, L::kWinUpClosable) & 1) win(c, L::kWinClose);
    NXLOG_I(kTag, "talk: native window closed (%s)", why);
}

void end_talk(::Ctx* c, const proto::Present& p) {
    close_window(c, 0, "talk ended");
    talk_text::clear("talk ended");
    NXLOG_I(kTag, "talk: talk %u with resident %u ended: %s", p.talk, p.chara ? p.chara : g_chara, p.why.c_str());
    g_talk = 0;
    g_asking = false;
    g_queued = false;
    g_wait = Wait::None;
}

bool apply(::Ctx* c, const proto::Present& p) {
    // Speaker-only: never display another player's conversation on this screen.
    if (p.flags & proto::kPresentWatcher) return true;
    switch (p.type) {
        case proto::PresentType::Start:
            g_talk = p.talk;
            g_asking = false;
            g_queued = false;
            g_chara = p.chara;
            NXLOG_I(kTag, "talk: talk %u with resident %u started (lane %u)", p.talk, p.chara, p.lane);
            face(c, p.chara);
            return true;
        case proto::PresentType::Queued:
            notices::post(kNotice, "Waiting to talk: " + p.why, kNoticeSeconds);
            g_ask_s = now_s();
            g_queued = true;
            return true;
        case proto::PresentType::End:
            if (g_talk && p.talk && p.talk != g_talk) return true;
            end_talk(c, p);
            return true;
        default: break;
    }
    if (p.talk != g_talk) return true;
    switch (p.type) {
        case proto::PresentType::Message:
            talk_text::set(p.talk, p.texts);
            return apply_message(c, p);
        case proto::PresentType::Choices:
            talk_text::set(p.talk, p.texts);
            return apply_choices(c, p);
        case proto::PresentType::Ui: {
            // Remote script UI runner is disabled on terminal client; answer immediately with no client-authored state.
            proto::Answer a;
            a.seq = p.seq;
            a.type = proto::AnswerType::UiDone;
            a.text_id = static_cast<uint16_t>(p.value);
            a.window_up = win(c, L::kWinUp) & 1;
            send_answer(a);
            g_wait = Wait::None;
            return true;
        }
        case proto::PresentType::Close:
            close_window(c, p.mode, "server closed window");
            return true;
        default:
            return true;
    }
}

void poll_wait(::Ctx* c) {
    if (g_wait == Wait::Advance) {
        bool done;
        if (g_wait_timed) {
            done = static_cast<int32_t>(win(c, L::kWinPicked)) >= 0;
        } else {
            const bool showing = win(c, L::kWinShowing) != 0;
            g_seen_showing = g_seen_showing || showing;
            done = (g_seen_showing && !showing) || (win(c, L::kWinAuto) & 1) || (!g_seen_showing && now_s() - g_wait_s > kShowSeconds);
        }
        if (!done) return;
        proto::Answer a;
        a.seq = g_wait_seq;
        a.type = proto::AnswerType::Advance;
        send_answer(a);
        g_wait = Wait::None;
        return;
    }
    if (g_wait != Wait::Choice) return;
    const int32_t picked = static_cast<int32_t>(win(c, L::kWinPicked));
    if (picked < 0) return;
    const uint32_t idx = static_cast<uint32_t>(win(c, L::kWinPickedIndex));
    proto::Answer a;
    a.seq = g_wait_seq;
    a.type = proto::AnswerType::Choice;
    a.index = static_cast<uint8_t>(idx);
    a.text_id = static_cast<uint16_t>(picked);
    send_answer(a);
    g_wait = Wait::None;
    if (win(c, L::kWinChoiceDone) & 1) win(c, L::kWinChoiceClose);
    if (win(c, L::kWinChoiceDone2) & 1) win(c, L::kWinChoiceClose2);
}

}  // namespace

void install(HookSet& hooks, uint64_t base) {
    g_base = base;
    hooks.add_entry(base + L::kTalkStart, &on_talk_start);
    talk_text::install(hooks, base);
    NXLOG_I(kTag, "talk: native Pokopia dialog/choice window driver installed (speaker-only)");
}

void remove() {
    talk_text::remove();
    clear();
    g_base = 0;
}

void clear() {
    g_todo.clear();
    g_talk = 0;
    g_chara = 0;
    g_asking = false;
    g_queued = false;
    g_wait = Wait::None;
    std::lock_guard<std::mutex> lk(g_mu);
    g_in.clear();
    g_intents.clear();
    g_answers.clear();
}

bool open() { return g_talk != 0; }

bool request_talk(uint16_t chara, uint16_t actor_id) {
    if (!g_base || g_talk || g_asking || chara >= L::kCharaCount) return false;
    proto::Intent in;
    in.type = proto::IntentType::Talk;
    in.chara = chara;
    in.actor = actor_id;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        in.seq = kSeqBase | ++g_seq;
        g_intents.push_back(in);
    }
    g_asking = true;
    g_ask_s = now_s();
    g_chara = chara;
    NXLOG_I(kTag, "talk: sent Talk intent %u for resident %u (actor 0x%x)", in.seq, chara, actor_id);
    return true;
}

void on_present(const proto::Present& p) {
    if (p.flags & proto::kPresentWatcher) return;
    std::lock_guard<std::mutex> lk(g_mu);
    g_in.push_back(p);
}

std::vector<proto::Intent> take_intents() {
    std::lock_guard<std::mutex> lk(g_mu);
    std::vector<proto::Intent> v;
    v.swap(g_intents);
    return v;
}

std::vector<proto::Answer> take_answers() {
    std::lock_guard<std::mutex> lk(g_mu);
    std::vector<proto::Answer> v;
    v.swap(g_answers);
    return v;
}

void game_frame(::Ctx* c, bool stage_up) {
    if (!g_base) return;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        while (!g_in.empty()) {
            g_todo.push_back(std::move(g_in.front()));
            g_in.pop_front();
        }
    }
    if (!stage_up) return;
    const double now = now_s();
    if (g_asking && now - g_ask_s > (g_queued ? kQueuedSeconds : kAskSeconds)) {
        g_asking = false;
        g_queued = false;
    }
    while (!g_todo.empty()) {
        if (!apply(c, g_todo.front())) break;
        g_todo.pop_front();
    }
    poll_wait(c);
}

}  // namespace nxrt::games::pkp::world::terminal::talk
