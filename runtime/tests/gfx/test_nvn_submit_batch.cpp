// SPDX-License-Identifier: GPL-3.0-or-later
// [nvn] submit_batch = adaptive (nvn_gpu.cpp): one flush per idle of the render thread while a vkQueueSubmit2 is cheap, frame batching
// while it costs more than submit_batch_cheap_us, idle flushes tried again every submit_batch_probe presents. With a threshold of 0 us
// every submission is too dear: after 8 measured flushes the back end batches per frame, and 4 presents later it tries again.
#include "nvn_app.h"
#include <cstdint>
#include <cstdio>

#include <nxrt/config.h>

#include "nvn_gpu_internal.h"
NXTEST_GROUP(gfx_nvn_submit_batch)

using namespace nvnapp;
namespace gpu = nxrt::nvn::be::gpu;

namespace {

constexpr int kW = 64, kH = 48;

// A clear-only frame: one submission and one present.
bool clear_frame(App& app) {
    const int idx = app.acquire();
    if (idx < 0) { std::printf("    acquire failed\n"); return false; }
    auto cb = app.make_cmdbuf();
    if (!cb) { std::printf("    no command buffer\n"); return false; }
    NVNcommandBuffer* c = cb->obj.get();
    NVNtexture* targets[] = {app.window_textures[idx]->obj.get()};
    app.api.nvnCommandBufferBeginRecording(c);
    app.api.nvnCommandBufferSetRenderTargets(c, 1, targets, nullptr, nullptr, nullptr);
    app.api.nvnCommandBufferSetViewport(c, 0, 0, kW, kH);
    app.api.nvnCommandBufferSetScissor(c, 0, 0, kW, kH);
    const float black[4] = {0, 0, 0, 1};
    app.api.nvnCommandBufferClearColor(c, 0, black, NVN_CLEAR_COLOR_MASK_RGBA);
    app.end_and_submit(*cb);
    app.api.nvnQueuePresentTexture(app.queue.get(), app.window.get(), idx);
    return true;
}

}  // namespace

NXTEST(adaptive_batches_per_frame_when_submits_are_dear_and_probes_again) {
    nxrt::config_set("nvn", "submit_batch", "adaptive");
    nxrt::config_set("nvn", "submit_batch_cheap_us", "0");
    nxrt::config_set("nvn", "submit_batch_probe", "4");
    {
        App app;
        App::Opts o;
        o.width = kW;
        o.height = kH;
        REQUIRE(app.init(o));
        const uint64_t s0 = gpu::counters().batch_mode_switches.load();
        CHECK(!gpu::submit_batch_frame_now());       // starts with idle flushes
        bool saw_frame = false;
        uint64_t switches = 0;
        for (int i = 0; i < 12; ++i) {
            REQUIRE(clear_frame(app));
            app.finish();                            // the render thread idles: each submission is a flush of its own
            saw_frame = saw_frame || gpu::submit_batch_frame_now();
            switches = gpu::counters().batch_mode_switches.load() - s0;
        }
        std::printf("    mode switches %llu, frame batching seen %d\n", static_cast<unsigned long long>(switches), saw_frame ? 1 : 0);
        CHECK(saw_frame);
        CHECK(switches >= 2);                        // to frame batching, and back for a probe
        CHECK_EQ(app.validation().errors, 0ull);
    }
    nxrt::config_set("nvn", "submit_batch", "auto");
    nxrt::config_set("nvn", "submit_batch_cheap_us", "300");
    nxrt::config_set("nvn", "submit_batch_probe", "600");
}
