// SPDX-License-Identifier: GPL-3.0-or-later
// [nvn] pool_lazy (nvn_gpu_pool.cpp): a pool larger than one cell is imported a run of cells at a time as binds touch them, and imports no
// bind used for [nvn] pool_lazy_idle presents are dropped. The harness's 64 MiB main pool with 1 MiB cells, resolved on the render thread
// the way the replay resolves vertex, index and storage bindings: only the cells touched are imported, a range across a boundary nothing
// holds yet gets one import over both cells, an idle import goes after clear-only frames and comes back on the next resolve.
#include "nvn_app.h"
#include <cstdint>
#include <cstdio>
#include <cstring>

#include <nxrt/config.h>
#include <nxrt/memory.h>

#include "nvn_gpu_internal.h"
NXTEST_GROUP(gfx_nvn_pool_lazy)

using namespace nvnapp;
namespace gpu = nxrt::nvn::be::gpu;

namespace {

constexpr int kW = 64, kH = 48;
constexpr uint64_t kCell = 1u << 20;

// The settings are read once per process: every case sets the same ones before its App starts the back end.
void lazy_settings() {
    nxrt::config_set("nvn", "pool_lazy", "on");
    nxrt::config_set("nvn", "pool_lazy_chunk_mb", "1");
    nxrt::config_set("nvn", "pool_lazy_idle", "4");
    nxrt::config_set("nvn", "pool_freeze", "on");          // (the harness pools are outside the heap: only the last case can freeze)
    nxrt::config_set("nvn", "pool_freeze_after", "4");
    nxrt::config_set("nvn", "tex_write_watch", "false");   // the freeze makes its own region over the heap
}

uint64_t main_address(App& app) { return app.api.nvnMemoryPoolGetBufferAddress(app.pool_main->obj.get()); }

gpu::BufRef resolve(uint64_t addr, uint64_t size) {
    gpu::BufRef r;
    gpu::run_on_render_thread([&] { r = gpu::resolve_buffer(addr, size); });
    return r;
}

// A clear-only frame: one submission and one present (the drop check runs at the start of a submission).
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
    app.api.nvnQueuePresentTexture(app.queue.get(), app.window.get(), idx);   // (no read-back: only the present count matters)
    return true;
}

}  // namespace

// Only the cells resolved are imported: cell 3 alone, then cells 5 and 6 as one import for a range across their boundary; a second range
// in cell 5 lands in that import. Far less than the 64 MiB pool is imported.
NXTEST(lazy_imports_only_the_cells_binds_touch) {
    lazy_settings();
    App app;
    App::Opts o;
    o.width = kW;
    o.height = kH;
    REQUIRE(app.init(o));
    const gpu::PoolLazyStats s0 = gpu::pool_lazy_stats();
    REQUIRE(s0.on);
    const uint64_t base = main_address(app);
    const gpu::BufRef a = resolve(base + 3 * kCell + 0x100, 48);
    const gpu::PoolLazyStats s1 = gpu::pool_lazy_stats();
    const gpu::BufRef b = resolve(base + 6 * kCell - 8, 24);
    const gpu::BufRef c = resolve(base + 5 * kCell + 0x10, 16);
    const gpu::PoolLazyStats s2 = gpu::pool_lazy_stats();
    std::printf("    imports %llu then %llu, live %lld KiB, spans %llu; a: avail 0x%llx, b: offset 0x%llx avail 0x%llx, c: offset 0x%llx\n",
                static_cast<unsigned long long>(s1.imports - s0.imports), static_cast<unsigned long long>(s2.imports - s1.imports),
                static_cast<long long>((s2.live_bytes - s0.live_bytes) >> 10), static_cast<unsigned long long>(s2.spans - s0.spans),
                static_cast<unsigned long long>(a.avail), static_cast<unsigned long long>(b.offset), static_cast<unsigned long long>(b.avail),
                static_cast<unsigned long long>(c.offset));
    CHECK(a.ok && b.ok && c.ok);
    CHECK(a.buffer != gpu::dummy_buffer() && b.buffer != gpu::dummy_buffer());
    CHECK_EQ(s1.imports - s0.imports, 1ull);
    CHECK_EQ(a.avail, kCell - 0x100);                  // the import is cell 3, nothing more
    CHECK_EQ(s2.imports - s1.imports, 1ull);           // cells 5 and 6 in one import, c found in it
    CHECK(b.buffer == c.buffer);
    CHECK_EQ(b.offset, kCell - 8);
    CHECK_EQ(b.avail, kCell + 8);
    CHECK_EQ(c.offset, 0x10ull);
    CHECK_EQ(s2.spans - s0.spans, 0ull);
    CHECK_EQ(s2.live_bytes - s0.live_bytes, static_cast<int64_t>(3 * kCell));
    // A range from cell 3 into cell 4 (free) needs an import overlapping cell 3's: some drivers refuse importing the same pages twice at
    // one address (the harness pool has no private views), so only the outcome is printed.
    const gpu::BufRef d = resolve(base + 4 * kCell - 16, 64);
    std::printf("    span across cells 3/4: %s\n", d.ok ? "imported" : "refused by the driver (dummy buffer)");
    CHECK_EQ(app.validation().errors, 0ull);
}

// An import no resolve used for pool_lazy_idle (4) presents is dropped once its submissions are done; resolving its cell again imports
// it again.
NXTEST(lazy_idle_imports_are_dropped_and_come_back) {
    lazy_settings();
    App app;
    App::Opts o;
    o.width = kW;
    o.height = kH;
    REQUIRE(app.init(o));
    REQUIRE(gpu::pool_lazy_stats().on);
    const uint64_t base = main_address(app);
    const gpu::BufRef a = resolve(base + 10 * kCell + 0x40, 48);
    REQUIRE(a.ok);
    const gpu::PoolLazyStats s0 = gpu::pool_lazy_stats();
    for (int i = 0; i < 12; ++i) REQUIRE(clear_frame(app));   // (the harness has command memory for 16 command buffers)
    app.finish();
    const gpu::PoolLazyStats s1 = gpu::pool_lazy_stats();
    const gpu::BufRef b = resolve(base + 10 * kCell + 0x40, 48);
    const gpu::PoolLazyStats s2 = gpu::pool_lazy_stats();
    std::printf("    dropped %llu (%lld KiB live after), re-imports %llu\n", static_cast<unsigned long long>(s1.dropped - s0.dropped),
                static_cast<long long>(s1.live_bytes >> 10), static_cast<unsigned long long>(s2.imports - s1.imports));
    CHECK(s1.dropped - s0.dropped >= 1);
    CHECK(s1.live_bytes < s0.live_bytes);
    CHECK(b.ok && b.buffer != gpu::dummy_buffer());
    CHECK_EQ(s2.imports - s1.imports, 1ull);
    CHECK_EQ(app.validation().errors, 0ull);
}

// [nvn] pool_freeze: a chunk only draws read (resolve_read) for pool_freeze_after (4) presents gets a device-local copy that draws read
// from then on; a CPU write into it is copied in at the next submission (the copy holds the new bytes); any other resolve thaws it back to
// the import. The pool lies in a heap of private memory (the Wine layout: [memory] heap_section = 0), where the write watch can arm it.
NXTEST(freeze_reads_copy_cpu_writes_and_thaw) {
    lazy_settings();
    nxrt::config_set("memory", "heap_section", "0");
    namespace mem = nxrt::mem;
    mem::shutdown();
    REQUIRE(mem::init());
    REQUIRE(mem::heap_create(64ull << 20));
    REQUIRE(mem::heap_commit(0, 64ull << 20));
    {
        App app;
        App::Opts o;
        o.width = kW;
        o.height = kH;
        REQUIRE(app.init(o));
        REQUIRE(gpu::pool_lazy_stats().freeze);
        // a 32 MiB pool at the start of the heap
        uint8_t* store = reinterpret_cast<uint8_t*>(mem::kHeapBase);
        NVNmemoryPool pool;
        std::memset(&pool, 0, sizeof pool);
        NVNmemoryPoolBuilder b;
        app.api.nvnMemoryPoolBuilderSetDevice(&b, app.device.get());
        app.api.nvnMemoryPoolBuilderSetDefaults(&b);
        app.api.nvnMemoryPoolBuilderSetStorage(&b, store, 32ull << 20);
        app.api.nvnMemoryPoolBuilderSetFlags(&b, NVN_MEMORY_POOL_FLAGS_CPU_UNCACHED | NVN_MEMORY_POOL_FLAGS_GPU_CACHED);
        REQUIRE(app.api.nvnMemoryPoolInitialize(&pool, &b));
        const uint64_t base = app.api.nvnMemoryPoolGetBufferAddress(&pool);
        const uint64_t at = base + 5 * kCell + 0x200;
        for (int i = 0; i < 64; ++i) store[5 * kCell + 0x200 + i] = static_cast<uint8_t>(i);
        const auto read = [&] {
            gpu::BufRef r;
            gpu::run_on_render_thread([&] { r = gpu::resolve_read(at, 64, gpu::kReadVertex); });
            return r;
        };
        const gpu::BufRef r0 = read();
        REQUIRE(r0.ok);
        const gpu::PoolLazyStats s0 = gpu::pool_lazy_stats();
        gpu::BufRef r1 = r0;
        for (int i = 0; i < 12 && r1.buffer == r0.buffer; ++i) {   // a read every frame keeps the chunk in use; frozen after 4 + up to 16
            REQUIRE(clear_frame(app));
            r1 = read();
        }
        const gpu::PoolLazyStats s1 = gpu::pool_lazy_stats();
        std::printf("    freezes %llu, frozen %lld KiB, read from the copy: %s\n", static_cast<unsigned long long>(s1.freezes - s0.freezes),
                    static_cast<long long>(s1.frozen_bytes >> 10), r1.buffer != r0.buffer ? "yes" : "no");
        CHECK(s1.freezes - s0.freezes >= 1);
        CHECK(r1.ok && r1.buffer != r0.buffer);
        // the CPU writes into the frozen chunk: copied in at the next submission
        store[5 * kCell + 0x210] = 0xab;
        REQUIRE(clear_frame(app));
        app.finish();
        const gpu::PoolLazyStats s2 = gpu::pool_lazy_stats();
        uint8_t got[64] = {};
        {
            nxrt::gfx::Buffer rb;
            REQUIRE(gpu::device().create_buffer(64, VK_BUFFER_USAGE_TRANSFER_DST_BIT, nxrt::gfx::MemoryUse::Readback, &rb, "test readback") == VK_SUCCESS);
            const gpu::BufRef rr = read();
            gpu::run_frame_sync([&](gpu::Frame& f) {
                const VkBufferCopy c = {rr.offset, 0, 64};
                vkCmdCopyBuffer(f.cb, rr.buffer, rb.buffer, 1, &c);
            });
            std::memcpy(got, rb.mapped, 64);
            gpu::device().destroy_buffer(rb);
        }
        std::printf("    copied in %llu KiB; the copy holds byte 0x10 = 0x%02x (want 0xab), byte 0x11 = 0x%02x (want 0x11)\n",
                    static_cast<unsigned long long>((s2.copied_bytes - s1.copied_bytes) >> 10), got[0x10], got[0x11]);
        CHECK(s2.copied_bytes - s1.copied_bytes >= 4096);
        CHECK_EQ(got[0x10], 0xab);
        CHECK_EQ(got[0x11], 0x11);
        // any other resolve of the chunk thaws it: the import again
        gpu::BufRef g2;
        gpu::run_on_render_thread([&] { g2 = gpu::resolve_buffer(at, 64); });
        const gpu::PoolLazyStats s3 = gpu::pool_lazy_stats();
        std::printf("    thaws %llu, generic resolve ok %d\n", static_cast<unsigned long long>(s3.thaws - s2.thaws), g2.ok ? 1 : 0);
        CHECK_EQ(s3.thaws - s2.thaws, 1ull);
        CHECK(g2.ok && g2.buffer != r1.buffer);
        CHECK_EQ(app.validation().errors, 0ull);
        app.api.nvnMemoryPoolFinalize(&pool);
        app.finish();
    }
    mem::shutdown();
}
