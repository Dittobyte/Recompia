// SPDX-License-Identifier: GPL-3.0-or-later
// Play mode settings page: the Display tab. What the game's own Settings screen cannot hold: the live render size, the fixed render size and the
// latency log, plus live numbers of the window.
#include "play_ui_page.h"

#include <atomic>

#include "imgui.h"
#include "nxrt/extras.h"
#include "nxrt/gfx_tuning.h"
#include "nxrt/lowlat.h"

namespace nxrt::play {
namespace ui {

// The size the game renders at and what happens to it on the way to the screen, live (#117): the picture the NVN back end presented last
// (the window texture's crop at the render scale) against the swapchain size, and the upscaler that fills the difference.
void render_size_line() {
    const gfx::Tuning& tu = gfx::tuning();
    const int sw = tu.present_src_w.load(std::memory_order_relaxed), sh = tu.present_src_h.load(std::memory_order_relaxed);
    const int ow = tu.present_out_w.load(std::memory_order_relaxed), oh = tu.present_out_h.load(std::memory_order_relaxed);
    if (sw <= 0 || sh <= 0 || ow <= 0 || oh <= 0) {
        ImGui::TextDisabled("Rendering: not known yet (no frame presented)");
        return;
    }
    const extras::UpscaleMode m = extras::upscale_mode();
    const char* how = "stretched";
    if (sw > ow || sh > oh) how = "scaled down";
    else if (m == extras::UpscaleMode::Fsr1) how = "upscaled with FSR 1";
    else if (m == extras::UpscaleMode::Nis) how = "upscaled with NIS";
    if (sw == ow && sh == oh) {
        ImGui::Text("Rendering %d x %d, shown at that size (no upscaling)", sw, sh);
    } else {
        ImGui::Text("Rendering %d x %d -> %s to %d x %d", sw, sh, how, ow, oh);
        if (sw < ow && sh <= oh && m != extras::UpscaleMode::Fsr1 && m != extras::UpscaleMode::Nis)
            ImGui::TextDisabled("Below the output size: FSR 1 upscales it sharper than the plain stretch (Upscaler, in the game's Settings screen).");
    }
    tip("The game's picture size right now (its targets times the render scale) and the size it is shown at (the window or the display).");
}

void resolution_group(Page& p) {
    DisplaySettings& d = p.edit.display;
    ImGui::SeparatorText("Resolution");
    render_size_line();
    ImGui::TextUnformatted("Fixed render size (0 = follow the window)");
    ImGui::SetNextItemWidth(px(120.0f));
    if (render_size_field("##render_w", &d.render_width)) mark(p);
    ImGui::SameLine();
    ImGui::TextUnformatted("x");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(px(120.0f));
    if (render_size_field("##render_h", &d.render_height)) mark(p);
    restart_badge();
    tip("Renders at exactly this size instead of the window size times the render scale (the game's Settings screen).");
}

// The latency diagnostics (nxrt/lowlat.h): the log switch and the numbers of NVIDIA Reflex or AMD Anti-Lag 2 while it runs. The mode and
// frames ahead are rows of the game's Settings screen.
void latency_group(Page& p) {
    ImGui::SeparatorText("Low latency");
    if (ImGui::Checkbox("Log timings##latency_log", &p.edit.extras.latency.log_timings)) mark(p);
    tip("Writes one line of latency timings to the log every second.");
    restart_badge();

    if (const extras::LowLatency* ll = extras::lowlat()) {
        const extras::LowLatency::Stats st = ll->stats();
        ImGui::Text("%s: enabled %s, input to present %.2f ms, driver input to GPU end %.2f ms, sleep %.2f ms", ll->backend_name(),
                    yes_no(st.enabled), st.input_to_present_ms, st.input_to_gpu_ms, st.sleep_ms_avg);
    } else {
        ImGui::TextDisabled("Not running: the renderer has not started its low-latency part yet, or the mode is off.");
    }
}

void display_page(const LiveStatus& live, Page& p) {
    resolution_group(p);
    latency_group(p);

    ImGui::SeparatorText("Live");
    ImGui::Text("Window: %s, present mode: %s", cstr(live.window_mode), cstr(live.present_mode));
    ImGui::Text("Display %.2f Hz, window %d x %d, %.1f fps", live.refresh_hz, live.width, live.height, live.fps);
}

}  // namespace ui
}  // namespace nxrt::play
