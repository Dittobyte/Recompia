// SPDX-License-Identifier: GPL-3.0-or-later
// Play mode settings page: the "Controls" window of the F1 overlay. The contract is play_ui.h. The page edits a working copy of the
// settings, but only the fields it shows (f1_fields): Apply and save puts them on the host's current settings, Revert replaces the copy,
// Factory defaults resets the fields the page shows, and nothing else reaches the game. Every other setting belongs to the game's Settings screen.
#include "play_ui_page.h"

#include <algorithm>
#include <cstdint>
#include <string>
#include <vector>

#include "imgui.h"
#include "play_game.h"

namespace nxrt::play {

using namespace ui;

namespace {

// The settings the page shows and edits; everything else in a Settings stays as the host has it (the game's Settings screen writes it).
void f1_fields(Settings& to, const Settings& from) {
    to.bindings = from.bindings;
    for (int a = 0; a < kActCount; ++a) to.out[a] = from.out[a];
    for (int i = 0; i < kPadSrcCount; ++i) to.pad.remap[i] = from.pad.remap[i];
    to.quit.pad = from.quit.pad;
    to.display.render_width = from.display.render_width;
    to.display.render_height = from.display.render_height;
    to.extras.latency.log_timings = from.extras.latency.log_timings;
}

// Changes made by the page that must hold before the copy is handed to the host: no bindings without an input, values in range.
void sanitize(Settings& s) {
    std::vector<Binding>& v = s.bindings;
    v.erase(std::remove_if(v.begin(), v.end(), [](const Binding& b) { return b.in.kind == InKind::None; }), v.end());
    for (Binding& b : v) b.ms = std::clamp(b.ms, 0, 5000);
    // A fixed render size is 0 (follow the window) or 320..16384 per side; the settings file rejects anything else.
    s.display.render_width = s.display.render_width <= 0 ? 0 : std::clamp(s.display.render_width, 320, 16384);
    s.display.render_height = s.display.render_height <= 0 ? 0 : std::clamp(s.display.render_height, 320, 16384);
}

// The page's fields go onto the host's current settings, so what the game's Settings screen changed meanwhile (and the live frame rate
// counter) is not put back to an old value.
void apply_now(UiHost& host, Page& p) {
    stop_rebind(host, p);
    Settings s = host.settings();
    f1_fields(s, p.edit);
    sanitize(s);
    host.apply(s);
    p.dirty = false;
}

void revert_to_saved(UiHost& host, Page& p) {
    stop_rebind(host, p);
    p.edit = host.settings();
    refresh_out_text(p);
    p.dirty = false;
}

void load_factory(UiHost& host, Page& p) {
    stop_rebind(host, p);
    f1_fields(p.edit, host.factory());
    refresh_out_text(p);
    mark(p);
}

}  // namespace

void draw_settings_page(UiHost& host) {
    static Page page;
    Page& p = page;
    static uint64_t seen_game_edits = 0;
    if (const uint64_t n = game_menu_edits(); n != seen_game_edits && !p.dirty) {   // changed in the game's own menu: F1's Apply must not put the old values back
        seen_game_edits = n;
        p.loaded = false;
    }
    if (!p.loaded) {
        p.edit = host.settings();
        refresh_out_text(p);
        p.loaded = true;
    }
    poll_capture(host, p);
    const LiveStatus live = host.status();

    ImGui::TextUnformatted("Graphics, sound, controller and mouse settings are in the game's own Settings screen.");

    if (host.capturing()) ImGui::TextColored(kYellow, "Press the key or mouse button for the binding, Escape cancels");
    else if (!p.notice.empty()) ImGui::TextColored(p.notice_warn ? kOrange : ImVec4(0.6f, 0.9f, 0.6f, 1.0f), "%s", p.notice.c_str());
    ImGui::TextDisabled("Settings file: %s", host.settings_path().c_str());
    if (p.dirty) {
        ImGui::SameLine();
        ImGui::TextColored(kOrange, "unsaved changes");
    }
    if (ImGui::Button("Apply and save")) apply_now(host, p);
    tip("Applies the changes to the running game (items marked 'restart' wait for the next start) and writes them to the settings file.");
    ImGui::SameLine();
    if (ImGui::Button("Revert")) revert_to_saved(host, p);
    tip("Drops the changes made since the last Apply and save.");
    ImGui::SameLine();
    if (ImGui::Button("Factory defaults")) load_factory(host, p);
    tip("Loads the factory values of what this menu shows into the page. Nothing changes until Apply and save.");
    ImGui::SameLine();
    if (ImGui::Button("Quit game")) host.request_quit_prompt();
    tip("Asks before closing the game. Unsaved settings changes are lost; the game's own save is not touched - save in the game first.");
    ImGui::TextDisabled("Controller: D-pad or left stick move, A choose, B back, + close.");
    ImGui::Separator();

    ImGui::PushItemWidth(std::max(px(200.0f), ImGui::GetContentRegionAvail().x * 0.42f));
    if (ImGui::BeginTabBar("settings_pages")) {
        if (ImGui::BeginTabItem("Display")) {
            display_page(live, p);
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("Controls")) {
            controls_page(host, live, p);
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("About")) {
            draw_about_page(host.settings_path());
            ImGui::EndTabItem();
        }
        ImGui::EndTabBar();
    }
    ImGui::PopItemWidth();
}

}  // namespace nxrt::play
