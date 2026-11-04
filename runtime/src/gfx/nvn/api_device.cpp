// SPDX-License-Identifier: GPL-3.0-or-later
// NVNdevice, NVNqueue, NVNsync, NVNevent and NVNwindow (S4d). These are heavy objects: Initialize creates the host
// object (nvn_core.h) and binds it to the guest object (GuestHeader); Finalize unbinds it. Every function checks that the
// guest object is ours (host_of) and answers 0 / null / NATIVE_ERROR when it is not. Anything that touches the GPU goes
// through nvn_gpu.h only.
//
// Not registered here, on purpose:
//   nvnDeviceGetProcAddress        already implemented by nvn_loader.cpp (device_get_proc_address).
//   nvnEventWait                   not in nvn_table.inc.
//   nvnEventSetDebugLabel          not in nvn_table.inc.
//
// Signatures without an entry in sigs.txt (the table has '?'), assumed here and not checked by NVN_REG:
//   ptrdiff_t nvnEventGetMemoryOffset(const NVNevent*)          (mirrors nvnEventBuilderGetMemoryOffset in api_builders.cpp)
//   int nvnWindowGetNumTextures(const NVNwindow*)
//   int nvnWindowGetNumActiveTextures(const NVNwindow*)
//   void nvnWindowSetNumActiveTextures(NVNwindow*, int)
//   void nvnSetExternalDebuggerEnabledNVX(NVNboolean)            (no-op)
// NVN2 entry points with no NVN1 signature, answered as the NVN2 driver does (sdk addresses of its functions):
//   const NVNmemoryPool* nvnEventGetMemoryPool(const NVNevent*)                                    (0x5E0DA0)
//   int nvnSyncCreateGLSync(const NVNsync*, uint64_t* gl_sync)                                     (0x5EDDE0)
//   NVNboolean nvnSyncInitializeFromFencedGLSync(NVNsync*, NVNdevice*, int gl_sync, int* status)   (0x5EDD00)
// The GL sync pair is GL interop: no GL context exists behind this back end, so both give the driver's answer for a missing GL.
//
// Layouts and enum values are those of the NVN header (third_party/nvn/nvn.h). Event signal mode WRITE is the header's
// NVN_EVENT_SIGNAL_MODE_WRITE. Constants used by the device info table: nvn_device_info.inc.
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "nxrt/config.h"
#include "nxrt/extras.h"
#include "nxrt/game.h"
#include "nvn_cmd.h"
#include "nvn_gpu.h"
#include "nvn_impl.h"
#include "nxrt/gauge.h"
#include "nxrt/log.h"

namespace nxrt::nvn {
namespace {

constexpr const char* kTag = "nvn";

// Live counts (nxrt/gauge.h): an object counts from its Initialize to its Finalize (or to an Initialize over it). A window also holds up to 4
// swapchain textures, counted in window_textures.
nxrt::GaugeCounter g_syncs("nvn.syncs");
nxrt::GaugeCounter g_windows("nvn.windows");
nxrt::GaugeCounter g_window_textures("nvn.window_textures");
void window_gone(const be::Window* w) {
    g_windows.sub(1);
    g_window_textures.sub(static_cast<int64_t>(w->textures.size()));
}

// Unknown command handles seen by nvnQueueSubmitCommands; a warning is logged for the first and then every 100th.
std::atomic<uint64_t> g_unknown_handles{0};

void note_unknown_handle(NVNcommandHandle handle, int count) {
    const uint64_t n = g_unknown_handles.fetch_add(1);
    if (n % 100 == 0)
        NXLOG_W(kTag, "nvnQueueSubmitCommands: unknown handle 0x%llx (count %d) skipped; %llu unknown so far",
                static_cast<unsigned long long>(handle), count, static_cast<unsigned long long>(n + 1));
}

// ---- device -------------------------------------------------------------------------------------------------------------
int device_info_value(int info) {
    switch (info) {
#define NVN_DEVICE_INFO_VALUE(name, value) case name: return value;
#include "nvn_device_info.inc"
#undef NVN_DEVICE_INFO_VALUE
        default: return 0;
    }
}

NVNboolean nvnDeviceInitialize(NVNdevice* device, const NVNdeviceBuilder* builder) {
    if (!device) return 0;
    const DeviceBuilderInfo info = builder ? decode(builder) : DeviceBuilderInfo{};
    auto* dev = new be::Device();
    dev->flags = info.flags;
    be::bind_guest(device, dev);
    return 1;
}

void nvnDeviceFinalize(NVNdevice* device) {
    if (!be::host_of<be::Device>(device)) return;
    be::unbind_guest(device);
}

void nvnDeviceSetDebugLabel(NVNdevice*, const char*) {}

// NVN 55 debugging calls the game asks for by name and never makes (signatures assumed from their names): accepted, nothing to do.
void nvnDeviceSetAutomaticCheckpointsEnable(NVNdevice*, NVNboolean) {}
void nvnDeviceSetAutomaticCheckpointsMask(NVNdevice*, uint32_t) {}
void nvnDeviceSetAutomaticCheckpointsSamplingInterval(NVNdevice*, uint32_t) {}
void nvnDeviceSetAutomaticCheckpointsByDebugGroup(NVNdevice*, NVNboolean) {}
void nvnDeviceSetCheckpointCallStacksEnable(NVNdevice*, NVNboolean) {}
void nvnDeviceSetCheckpointMaxCallStacksDepth(NVNdevice*, int) {}

void nvnDeviceGetInteger(const NVNdevice* device, NVNdeviceInfo info, int* out) {
    if (!out) return;
    (void)device;   // the values do not depend on the device (the game asks before and after nvnDeviceInitialize)
    if (game::info().platform == game::Platform::Switch2) {
        // NVN2 (Switch 2 SDK 20.5, docs/nvn2_abi.md section 1): the values that differ from NVN1; the rest keep NVN1's numbering.
        switch (static_cast<int>(info)) {
            case 0x00: *out = 231; return;          // API_MAJOR_VERSION
            case 0x01: *out = 30; return;           // API_MINOR_VERSION
            case 0x06: *out = 32; return;           // VERTEX_BUFFER_BINDINGS
            case 0x0E: *out = 32; return;           // VERTEX_ATTRIBUTES
            case 0x1A: *out = 0x4000; return;       // SHADER_SCRATCH_MEMORY_GRANULARITY
            case 0x1C: case 0x1F: *out = 1024; return;
            case 0x20: *out = 0x7FFFFFFF; return;   // MAX_COMPUTE_DISPATCH_WORK_GROUPS_X
            case 0x2C: *out = 16; return;           // MAX_TEXTURE_LEVELS
            case 0x2E: case 0x2F: *out = 201; return;   // GLSLC max/min supported GPU code major
            case 0x30: *out = 17; return;           // GLSLC max supported GPU code minor
            case 0x31: *out = 0; return;            // GLSLC min supported GPU code minor
            case 0x4E: *out = 2048; return;         // SHADER_CODE_MEMORY_POOL_PADDING_SIZE
            case 0x5A: *out = 0; return;            // SUPPORTS_DEBUG_LAYER
            default: break;
        }
    }
    *out = device_info_value(static_cast<int>(info));
}

uint64_t nvnDeviceGetCurrentTimestampInNanoseconds(const NVNdevice* device) {
    return be::host_of<be::Device>(device) ? be::gpu::timestamp_ns() : 0;
}

void nvnDeviceSetIntermediateShaderCache(NVNdevice*, int) {}

NVNtextureHandle nvnDeviceGetTextureHandle(const NVNdevice* device, int texture_id, int sampler_id) {
    if (!be::host_of<be::Device>(device)) return 0;
    return be::make_texture_handle(static_cast<uint32_t>(texture_id), static_cast<uint32_t>(sampler_id));
}

NVNtextureHandle nvnDeviceGetTexelFetchHandle(const NVNdevice* device, int texture_id) {
    if (!be::host_of<be::Device>(device)) return 0;
    return be::make_texture_handle(static_cast<uint32_t>(texture_id), 0);
}

NVNimageHandle nvnDeviceGetImageHandle(const NVNdevice* device, int texture_id) {
    if (!be::host_of<be::Device>(device)) return 0;
    return static_cast<uint64_t>(static_cast<uint32_t>(texture_id));
}

void nvnDeviceInstallDebugCallback(NVNdevice*, PFNNVNDEBUGCALLBACKPROC, void*, NVNboolean) {}

NVNdebugDomainId nvnDeviceGenerateDebugDomainId(const NVNdevice* device, const char*) {
    be::Device* dev = be::host_of<be::Device>(device);
    return dev ? static_cast<NVNdebugDomainId>(dev->debug_domain.fetch_add(1)) : 0;
}

void nvnDeviceSetWindowOriginMode(NVNdevice* device, NVNwindowOriginMode mode) {
    if (be::Device* dev = be::host_of<be::Device>(device)) {
        dev->window_origin = static_cast<int>(mode);
        be::gpu::set_window_modes(dev->window_origin, dev->depth_mode);
    }
}

void nvnDeviceSetDepthMode(NVNdevice* device, NVNdepthMode mode) {
    if (be::Device* dev = be::host_of<be::Device>(device)) {
        dev->depth_mode = static_cast<int>(mode);
        be::gpu::set_window_modes(dev->window_origin, dev->depth_mode);
    }
}

NVNboolean nvnDeviceRegisterFastClearColor(NVNdevice* device, const float*, NVNformat) {
    return be::host_of<be::Device>(device) ? 1 : 0;
}

NVNboolean nvnDeviceRegisterFastClearColori(NVNdevice* device, const int*, NVNformat) {
    return be::host_of<be::Device>(device) ? 1 : 0;
}

NVNboolean nvnDeviceRegisterFastClearColorui(NVNdevice* device, const uint32_t*, NVNformat) {
    return be::host_of<be::Device>(device) ? 1 : 0;
}

NVNboolean nvnDeviceRegisterFastClearDepth(NVNdevice* device, float) {
    return be::host_of<be::Device>(device) ? 1 : 0;
}

NVNwindowOriginMode nvnDeviceGetWindowOriginMode(const NVNdevice* device) {
    const be::Device* dev = be::host_of<be::Device>(device);
    return static_cast<NVNwindowOriginMode>(dev ? dev->window_origin : NVN_WINDOW_ORIGIN_MODE_LOWER_LEFT);
}

NVNdepthMode nvnDeviceGetDepthMode(const NVNdevice* device) {
    const be::Device* dev = be::host_of<be::Device>(device);
    return static_cast<NVNdepthMode>(dev ? dev->depth_mode : NVN_DEPTH_MODE_NEAR_IS_MINUS_W);
}

uint64_t nvnDeviceGetTimestampInNanoseconds(const NVNdevice* device, const NVNcounterData* counter) {
    if (!be::host_of<be::Device>(device) || !counter) return 0;
    return counter->timestamp;
}

void nvnDeviceApplyDeferredFinalizes(NVNdevice*, int) {}

// The handle table is global, so the device is not needed (and is not checked: a handle must not outlive the game's
// finalize because the device pointer it passed did not resolve).
void nvnDeviceFinalizeCommandHandle(NVNdevice*, NVNcommandHandle handle) {
    if (handle) be::handle_release(handle);
}

void nvnDeviceWalkDebugDatabase(const NVNdevice*, NVNdebugObjectType, PFNNVNWALKDEBUGDATABASECALLBACKPROC, void*) {}

NVNseparateTextureHandle nvnDeviceGetSeparateTextureHandle(const NVNdevice* device, int texture_id) {
    NVNseparateTextureHandle h{};
    if (be::host_of<be::Device>(device)) h.value = static_cast<uint64_t>(static_cast<uint32_t>(texture_id));
    return h;
}

NVNseparateSamplerHandle nvnDeviceGetSeparateSamplerHandle(const NVNdevice* device, int sampler_id) {
    NVNseparateSamplerHandle h{};
    if (be::host_of<be::Device>(device)) h.value = static_cast<uint64_t>(static_cast<uint32_t>(sampler_id));
    return h;
}

NVNboolean nvnDeviceIsExternalDebuggerAttached(const NVNdevice*) { return 0; }

// ---- queue --------------------------------------------------------------------------------------------------------------
NVNboolean nvnQueueInitialize(NVNqueue* queue, const NVNqueueBuilder* builder) {
    if (!queue) return 0;
    const QueueBuilderInfo info = builder ? decode(builder) : QueueBuilderInfo{};
    auto* q = new be::Queue();
    q->device = be::host_of<be::Device>(info.device);
    q->flags = info.flags;
    q->command_memory = info.command_memory;
    q->compute_memory = info.compute_memory;
    q->control_memory = info.control_memory;
    be::bind_guest(queue, q);
    return 1;
}

void nvnQueueFinalize(NVNqueue* queue) {
    if (!be::host_of<be::Queue>(queue)) return;
    be::gpu::finish();
    be::unbind_guest(queue);
}

void nvnQueueSetDebugLabel(NVNqueue*, const char*) {}

void nvnQueueSubmitCommands(NVNqueue* queue, int count, const NVNcommandHandle* handles) {
    if (!be::host_of<be::Queue>(queue)) return;
    std::vector<be::Ref<be::CmdList>> lists;
    uint32_t gpu_out = 0;   // CmdList::gpu_out of every list ([nvn] gpu_overlap guard, sync census)
    if (handles && count > 0) {
        lists.reserve(static_cast<size_t>(count));
        for (int i = 0; i < count; ++i) {
            be::Ref<be::CmdList> list = be::handle_lookup(handles[i]);
            if (list) { gpu_out |= list->gpu_out; lists.push_back(std::move(list)); }
            else note_unknown_handle(handles[i], count);
        }
    }
    sync_census_submit(be::gpu::submit(lists), gpu_out);
}

void nvnQueueFlush(NVNqueue* queue) {
    if (!be::host_of<be::Queue>(queue)) return;
    be::gpu::flush();
}

void nvnQueueFinish(NVNqueue* queue) {
    if (!be::host_of<be::Queue>(queue)) return;
    sync_census_reader(kCensusQueueFinish);
    be::gpu::finish();
}

// Shared by nvnWindowAcquireTexture and nvnQueueAcquireTexture (the queue variant passes no sync object).
NVNwindowAcquireTextureResult acquire_texture(be::Window* w, NVNsync* sync, int* index) {
    if (!w) return NVN_WINDOW_ACQUIRE_TEXTURE_RESULT_NATIVE_ERROR;
    std::lock_guard<std::mutex> lk(w->lock);
    const int total = static_cast<int>(w->textures.size());
    const int n = (w->active > 0 && w->active < total) ? w->active : total;
    if (n <= 0) return NVN_WINDOW_ACQUIRE_TEXTURE_RESULT_NATIVE_ERROR;
    const int slot = w->next_acquire % n;
    w->next_acquire = slot + 1;
    if (index) *index = slot;
    if (be::Sync* s = be::host_of<be::Sync>(sync)) {
        s->serial.store(be::gpu::last_serial());
        s->arm_frame.store(be::gpu::presents_queued(), std::memory_order_relaxed);
        s->armed.store(true);
    }
    return NVN_WINDOW_ACQUIRE_TEXTURE_RESULT_SUCCESS;
}

void nvnQueuePresentTexture(NVNqueue* queue, NVNwindow* window, int index) {
    if (!be::host_of<be::Queue>(queue)) return;
    be::Window* w = be::host_of<be::Window>(window);
    if (!w) return;
    if (index < 0 || index >= static_cast<int>(w->textures.size())) {
        NXLOG_W(kTag, "nvnQueuePresentTexture: index %d is not one of the %zu window textures; not presented", index, w->textures.size());
        return;
    }
    be::gpu::present(w, index);
}

NVNqueueAcquireTextureResult nvnQueueAcquireTexture(NVNqueue* queue, NVNwindow* window, int* index) {
    if (!be::host_of<be::Queue>(queue)) return NVN_QUEUE_ACQUIRE_TEXTURE_RESULT_NATIVE_ERROR;
    return static_cast<NVNqueueAcquireTextureResult>(acquire_texture(be::host_of<be::Window>(window), nullptr, index));
}

NVNqueueGetErrorResult nvnQueueGetError(NVNqueue*, NVNqueueErrorInfo*) {
    return NVN_QUEUE_GET_ERROR_RESULT_GPU_NO_ERROR;
}

size_t nvnQueueGetTotalCommandMemoryUsed(NVNqueue*) { return 0; }
size_t nvnQueueGetTotalControlMemoryUsed(NVNqueue*) { return 0; }
size_t nvnQueueGetTotalComputeMemoryUsed(NVNqueue*) { return 0; }
void nvnQueueResetMemoryUsageCounts(NVNqueue*) {}

void nvnQueueFenceSync(NVNqueue* queue, NVNsync* sync, NVNsyncCondition, int) {
    if (!be::host_of<be::Queue>(queue)) return;
    be::Sync* s = be::host_of<be::Sync>(sync);
    if (!s) return;
    s->serial.store(be::gpu::last_serial());   // a serial of 0 reads as already signaled (see nvnSyncWait)
    s->arm_frame.store(be::gpu::presents_queued(), std::memory_order_relaxed);
    s->armed.store(true);
}

// One GPU queue, in order: a later command already waits for an earlier one, so there is nothing to do.
NVNboolean nvnQueueWaitSync(NVNqueue* queue, const NVNsync* sync) {
    return be::host_of<be::Queue>(queue) && be::host_of<be::Sync>(sync) ? 1 : 0;
}

// ---- sync ---------------------------------------------------------------------------------------------------------------
NVNboolean nvnSyncInitialize(NVNsync* sync, NVNdevice*) {
    if (!sync) return 0;
    const bool was_live = be::host_of<be::Sync>(sync) != nullptr;   // initialised over a live sync: replaced, not added
    be::bind_guest(sync, new be::Sync());
    if (!was_live) g_syncs.add(1);
    return 1;
}

// GL interop (NVN2). The driver answers 4 (leaving *gl_sync alone) when it cannot export the sync, and false with *status = 4 when its
// GL interop interface is missing; here there is never a GL context.
constexpr int kGlSyncFailed = 4;
int nvnSyncCreateGLSync(const NVNsync*, uint64_t*) { return kGlSyncFailed; }
NVNboolean nvnSyncInitializeFromFencedGLSync(NVNsync*, NVNdevice*, int, int* status) {
    if (status) *status = kGlSyncFailed;
    return 0;
}

void nvnSyncFinalize(NVNsync* sync) {
    if (!be::host_of<be::Sync>(sync)) return;
    g_syncs.sub(1);
    be::unbind_guest(sync);
}

void nvnSyncSetDebugLabel(NVNsync*, const char*) {}

namespace {
// [nvn] gpu_overlap: on, the blocking waits of one thread run one fence behind (gpu_overlap_guarded). Read once.
bool gpu_overlap_on() {
    static const bool on = [] {
        const std::string v = nxrt::config_get_str("nvn", "gpu_overlap", "off");
        const bool b = v == "on" || v == "true" || v == "1";
        if (b) NXLOG_I(kTag, "gpu_overlap on: a blocking nvnSyncWait waits for the fence the thread waited for before (the GPU runs a frame behind)");
        return b;
    }();
    return on;
}
thread_local uint64_t t_overlap_deferred = 0;   // the fence this thread's last blocking wait put off (gpu_overlap_target)
// The newest submission holding a command whose GPU result the CPU may read (CmdList::gpu_out & kGoGuard): a wait that would run behind
// it waits in full (gpu_overlap_guarded).
std::atomic<uint64_t> g_guard_serial{0};

// [nvn] sync_census (on with gpu_overlap): what the game waits for and reads back, one Info line every 10 s ("nvn: sync census ...").
// Any thread; relaxed counters, read and zeroed by the line.
struct Census {
    std::atomic<uint64_t> waits{0}, done_at_entry{0}, polls{0}, unarmed{0}, blocked_ns{0};
    std::atomic<uint64_t> ahead_sum{0}, ahead_max{0}, ahead_b[4]{};   // submissions queued after the waited serial: 0, 1-4, 5-16, 17+
    std::atomic<uint64_t> frames_b[4]{};                              // presents between the sync's arming and the wait: 0, 1, 2, 3+
    std::atomic<uint64_t> behind{0}, behind_subs{0}, guard_full{0}, rec_waits{0};
    std::atomic<uint64_t> submits{0}, out_b[be::kGoBits]{};
    std::atomic<uint64_t> readers[kCensusReaders]{};
    std::atomic<uint64_t> next_log_ns{0};
};
Census g_census;
bool census_on() {
    static const bool on = gpu_overlap_on() || nxrt::config_get_bool("nvn", "sync_census", false);
    return on;
}
uint64_t mono_ns() {
    return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
}
void census_maybe_log() {
    Census& c = g_census;
    const uint64_t now = mono_ns();
    uint64_t next = c.next_log_ns.load(std::memory_order_relaxed);
    if (next == 0) { c.next_log_ns.compare_exchange_strong(next, now + 10'000'000'000ull); return; }
    if (now < next || !c.next_log_ns.compare_exchange_strong(next, now + 10'000'000'000ull)) return;
    auto x = [](std::atomic<uint64_t>& a) { return static_cast<unsigned long long>(a.exchange(0, std::memory_order_relaxed)); };
    static const char* const kOutNames[be::kGoBits] = {"samples", "stamp", "counter", "value", "event", "tex2buf",
                                                       "buf2buf", "clearbuf", "dispatch", "storage", "xfb", "fence"};
    char outs[200] = {};
    size_t q = 0;
    for (int i = 0; i < be::kGoBits; ++i) {
        const unsigned long long n = x(c.out_b[i]);
        if (n && q < sizeof outs - 24) q += static_cast<size_t>(std::snprintf(outs + q, sizeof outs - q, " %s %llu", kOutNames[i], n));
    }
    const unsigned long long w = x(c.waits), as = x(c.ahead_sum), am = x(c.ahead_max);
    const unsigned long long a0 = x(c.ahead_b[0]), a1 = x(c.ahead_b[1]), a2 = x(c.ahead_b[2]), a3 = x(c.ahead_b[3]);
    const unsigned long long f0 = x(c.frames_b[0]), f1 = x(c.frames_b[1]), f2 = x(c.frames_b[2]), f3 = x(c.frames_b[3]);
    const unsigned long long bl = x(c.blocked_ns), de = x(c.done_at_entry), po = x(c.polls), un = x(c.unarmed);
    const unsigned long long bh = x(c.behind), bs = x(c.behind_subs), gf = x(c.guard_full), rw = x(c.rec_waits), sb = x(c.submits);
    NXLOG_I(kTag,
            "sync census (10 s): blocking waits %llu (submissions queued after the waited one: mean %.1f max %llu; 0:%llu 1-4:%llu 5-16:%llu 17+:%llu; "
            "presents since the sync was armed 0:%llu 1:%llu 2:%llu 3+:%llu), %.1f ms blocked, already done %llu, polls %llu, unarmed %llu | "
            "gpu_overlap: behind %llu (%.1f submissions), full by guard %llu, waits for recording %llu | submits %llu, with GPU outputs:%s | "
            "CPU reads: event %llu, pool invalidate %llu, buffer invalidate %llu, read texels %llu, invalidate texels %llu, queue finish %llu",
            w, w ? static_cast<double>(as) / static_cast<double>(w) : 0.0, am, a0, a1, a2, a3, f0, f1, f2, f3, static_cast<double>(bl) / 1e6, de, po,
            un, bh, bh ? static_cast<double>(bs) / static_cast<double>(bh) : 0.0, gf, rw, sb, q ? outs : " none", x(c.readers[0]),
            x(c.readers[1]), x(c.readers[2]), x(c.readers[3]), x(c.readers[4]), x(c.readers[5]));
}
}  // namespace
}  // namespace

void sync_census_reader(int what) {
    if (what < 0 || what >= kCensusReaders || !census_on()) return;
    g_census.readers[what].fetch_add(1, std::memory_order_relaxed);
}

void sync_census_submit(uint64_t serial, uint32_t gpu_out) {
    if (gpu_out & be::kGoGuard) {
        uint64_t cur = g_guard_serial.load(std::memory_order_relaxed);
        while (cur < serial && !g_guard_serial.compare_exchange_weak(cur, serial)) {}
    }
    if (!census_on()) return;
    g_census.submits.fetch_add(1, std::memory_order_relaxed);
    for (int i = 0; i < be::kGoBits; ++i)
        if (gpu_out & (1u << i)) g_census.out_b[i].fetch_add(1, std::memory_order_relaxed);
    census_maybe_log();
}

// [nvn] gpu_overlap (after LASRecomp's overlap_defer): a blocking wait for serial waits for the serial this thread's previous blocking wait
// asked for instead, and that one is put off to the next wait. The game waits for frame N's fence before it records frame N+1, which
// leaves the GPU idle while the CPU records; waiting for N-1 keeps one frame of GPU work queued. *deferred is the thread's put-off serial;
// returns the serial to wait for (serial itself when nothing older is put off). Pure (the unit tests call it).
uint64_t gpu_overlap_target(uint64_t* deferred, uint64_t serial) {
    const uint64_t prev = *deferred;
    if (serial > prev) *deferred = serial;
    return prev && prev < serial ? prev : serial;
}

// gpu_overlap_target with the read-back guard: when a submission after the older target holds a command whose result the CPU may read
// (guard_serial > target: counter / timestamp / value reports, event signals, copies into buffers), the wait is a full one for serial
// (*forced = true). The put-off serial is serial either way, so the next wait runs behind again. Pure (unit tests).
uint64_t gpu_overlap_guarded(uint64_t* deferred, uint64_t serial, uint64_t guard_serial, bool* forced) {
    const uint64_t target = gpu_overlap_target(deferred, serial);
    *forced = target != serial && guard_serial > target;
    return *forced ? serial : target;
}

namespace {

// A wait with a timeout of 0 is a poll and answers for the serial asked. With [nvn] gpu_overlap a blocking wait may return before its
// serial completed, under two guards. (1) It returns only once the render thread has RECORDED serial (wait_recorded): the replay's own
// CPU reads of game memory for that work (texture uploads, event sums, descriptors) are done before the game goes on, as without the
// option; only GPU execution runs behind. (2) gpu_overlap_guarded: a CPU-readable GPU result queued after the older target makes it a
// full wait. Not guarded (not knowable here): the game's CPU writes into pool memory that the still-running submission reads (uniform
// rings, vertex data); safe only when the game buffers that memory one frame deeper than its waits imply. Texture read-backs and
// nvnMemoryPoolInvalidateMappedRange (compute results) wait for themselves.
NVNsyncWaitResult nvnSyncWait(const NVNsync* sync, uint64_t timeout_ns) {
    const be::Sync* s = be::host_of<be::Sync>(sync);
    const bool census = census_on();
    if (!s || !s->armed.load()) {
        if (census && s) g_census.unarmed.fetch_add(1, std::memory_order_relaxed);
        return NVN_SYNC_WAIT_RESULT_ALREADY_SIGNALED;
    }
    const uint64_t serial = s->serial.load();
    if (serial == 0 || be::gpu::serial_done(serial)) {
        if (census) g_census.done_at_entry.fetch_add(1, std::memory_order_relaxed);
        return NVN_SYNC_WAIT_RESULT_ALREADY_SIGNALED;
    }
    uint64_t t0 = 0;
    if (census) {
        Census& c = g_census;
        if (!timeout_ns) {
            c.polls.fetch_add(1, std::memory_order_relaxed);
        } else {
            c.waits.fetch_add(1, std::memory_order_relaxed);
            const uint64_t last = be::gpu::last_serial(), ahead = last > serial ? last - serial : 0;
            c.ahead_sum.fetch_add(ahead, std::memory_order_relaxed);
            uint64_t m = c.ahead_max.load(std::memory_order_relaxed);
            while (ahead > m && !c.ahead_max.compare_exchange_weak(m, ahead)) {}
            c.ahead_b[ahead == 0 ? 0 : ahead <= 4 ? 1 : ahead <= 16 ? 2 : 3].fetch_add(1, std::memory_order_relaxed);
            const uint64_t pf = be::gpu::presents_queued(), af = s->arm_frame.load(std::memory_order_relaxed);
            const uint64_t fr = pf > af ? pf - af : 0;
            c.frames_b[fr > 3 ? 3 : fr].fetch_add(1, std::memory_order_relaxed);
            t0 = mono_ns();
        }
    }
    struct Blocked {
        uint64_t t0;
        ~Blocked() { if (t0) g_census.blocked_ns.fetch_add(mono_ns() - t0, std::memory_order_relaxed); }
    } blocked{t0};
    if (timeout_ns && gpu_overlap_on()) {
        uint64_t d = t_overlap_deferred;
        bool forced = false;
        const uint64_t target = gpu_overlap_guarded(&d, serial, g_guard_serial.load(), &forced);
        if (target != serial) {   // guard 1: serial's replay is done before the game goes on
            bool waited = false;
            if (!be::gpu::wait_recorded(serial, timeout_ns, &waited)) return NVN_SYNC_WAIT_RESULT_TIMEOUT_EXPIRED;
            if (census && waited) g_census.rec_waits.fetch_add(1, std::memory_order_relaxed);
        }
        if (!be::gpu::wait_serial(target, timeout_ns)) return NVN_SYNC_WAIT_RESULT_TIMEOUT_EXPIRED;   // nothing put off then
        t_overlap_deferred = d;
        if (census) {
            if (forced) {
                g_census.guard_full.fetch_add(1, std::memory_order_relaxed);
            } else if (target != serial) {
                g_census.behind.fetch_add(1, std::memory_order_relaxed);
                g_census.behind_subs.fetch_add(serial - target, std::memory_order_relaxed);
            }
        }
        return NVN_SYNC_WAIT_RESULT_CONDITION_SATISFIED;
    }
    return be::gpu::wait_serial(serial, timeout_ns) ? NVN_SYNC_WAIT_RESULT_CONDITION_SATISFIED
                                                    : NVN_SYNC_WAIT_RESULT_TIMEOUT_EXPIRED;
}

// ---- event --------------------------------------------------------------------------------------------------------------
// The 32-bit value of an event: a 4-byte aligned word inside the storage of its pool; null when there is none.
uint32_t* event_word(const be::Event* e) {
    if (!e || !e->pool || !e->pool->base || e->offset < 0 || e->offset % 4 != 0) return nullptr;
    if (static_cast<uint64_t>(e->offset) + 4 > e->pool->size) return nullptr;
    return reinterpret_cast<uint32_t*>(e->pool->base + e->offset);
}

NVNboolean nvnEventInitialize(NVNevent* event, const NVNeventBuilder* builder) {
    if (!event) return 0;
    const EventBuilderInfo info = builder ? decode(builder) : EventBuilderInfo{};
    auto* e = new be::Event();
    e->pool = be::host_of<be::MemoryPool>(info.pool);
    e->guest_pool = info.pool;
    e->offset = info.offset;
    be::bind_guest(event, e);
    return 1;
}

const NVNmemoryPool* nvnEventGetMemoryPool(const NVNevent* event) {
    const be::Event* e = be::host_of<be::Event>(event);
    return e ? e->guest_pool : nullptr;
}

void nvnEventFinalize(NVNevent* event) {
    if (!be::host_of<be::Event>(event)) return;
    be::unbind_guest(event);
}

uint32_t nvnEventGetValue(const NVNevent* event) {
    sync_census_reader(kCensusEventGet);
    uint32_t* w = event_word(be::host_of<be::Event>(event));
    if (!w) return 0;
    return std::atomic_ref<uint32_t>(*w).load(std::memory_order_acquire);
}

void nvnEventSignal(NVNevent* event, NVNeventSignalMode mode, uint32_t value) {
    uint32_t* w = event_word(be::host_of<be::Event>(event));
    if (!w) return;
    std::atomic_ref<uint32_t> a(*w);
    if (mode == NVN_EVENT_SIGNAL_MODE_ADD) a.fetch_add(value, std::memory_order_release);
    else a.store(value, std::memory_order_release);
}

ptrdiff_t nvnEventGetMemoryOffset(const NVNevent* event) {
    const be::Event* e = be::host_of<be::Event>(event);
    return e ? static_cast<ptrdiff_t>(e->offset) : 0;
}

// ---- window -------------------------------------------------------------------------------------------------------------
NVNboolean nvnWindowInitialize(NVNwindow* window, const NVNwindowBuilder* builder) {
    if (!window) return 0;
    const WindowBuilderInfo info = builder ? decode(builder) : WindowBuilderInfo{};
    if (be::Window* old = be::host_of<be::Window>(window)) window_gone(old);   // initialised over a live window: the old one is replaced
    auto* w = new be::Window();
    for (int i = 0; i < info.texture_count && i < 4; ++i) {
        if (!info.textures[i]) continue;
        be::Texture* t = be::host_of<be::Texture>(info.textures[i]);
        if (t) w->textures.push_back(be::Ref<be::Texture>::share(t));
    }
    w->present_interval = info.present_interval;
    w->native_window = info.native_window;
    w->hdr = info.hdr;
    if (w->hdr.color_space >= 0 || w->hdr.has_display || w->hdr.has_content)   // the game asks for an HDR window: tell the HDR output
        extras::hdr_note_window_hdr(w->hdr.color_space, w->hdr.has_display ? w->hdr.display : nullptr, w->hdr.has_content ? w->hdr.content : nullptr);
    be::bind_guest(window, w);
    g_windows.add(1);
    g_window_textures.add(static_cast<int64_t>(w->textures.size()));
    return 1;
}

void nvnWindowFinalize(NVNwindow* window) {
    const be::Window* w = be::host_of<be::Window>(window);
    if (!w) return;
    window_gone(w);
    be::unbind_guest(window);
}

void nvnWindowSetDebugLabel(NVNwindow*, const char*) {}

NVNwindowAcquireTextureResult nvnWindowAcquireTexture(NVNwindow* window, NVNsync* sync, int* index) {
    return acquire_texture(be::host_of<be::Window>(window), sync, index);
}

void* nvnWindowGetNativeWindow(const NVNwindow* window) {
    const be::Window* w = be::host_of<be::Window>(window);
    return w ? w->native_window : nullptr;
}

int nvnWindowGetPresentInterval(const NVNwindow* window) {
    const be::Window* w = be::host_of<be::Window>(window);
    return w ? w->present_interval : 0;
}

void nvnWindowSetPresentInterval(NVNwindow* window, int interval) {
    be::Window* w = be::host_of<be::Window>(window);
    if (!w) return;
    std::lock_guard<std::mutex> lk(w->lock);
    w->present_interval = interval;
}

void nvnWindowSetCrop(NVNwindow* window, int x, int y, int width, int height) {
    be::Window* w = be::host_of<be::Window>(window);
    if (!w) return;
    std::lock_guard<std::mutex> lk(w->lock);
    w->crop[0] = x;
    w->crop[1] = y;
    w->crop[2] = width;
    w->crop[3] = height;
}

void nvnWindowGetCrop(const NVNwindow* window, NVNrectangle* out) {
    const be::Window* w = be::host_of<be::Window>(window);
    if (!w || !out) return;
    out->x = w->crop[0];
    out->y = w->crop[1];
    out->width = w->crop[2];
    out->height = w->crop[3];
}

int nvnWindowGetNumTextures(const NVNwindow* window) {
    const be::Window* w = be::host_of<be::Window>(window);
    return w ? static_cast<int>(w->textures.size()) : 0;
}

// The count set by nvnWindowSetNumActiveTextures; when none was set (0), every texture is active.
int nvnWindowGetNumActiveTextures(const NVNwindow* window) {
    const be::Window* w = be::host_of<be::Window>(window);
    if (!w) return 0;
    return w->active > 0 ? w->active : static_cast<int>(w->textures.size());
}

void nvnWindowSetNumActiveTextures(NVNwindow* window, int count) {
    be::Window* w = be::host_of<be::Window>(window);
    if (!w) return;
    std::lock_guard<std::mutex> lk(w->lock);
    w->active = count;
}

// NVN2 HDR metadata of a live window (the sdk driver forwards it to the display; here it goes to the HDR output, src/gfx/extras).
void nvnWindowSetHdrDisplayMetadata(NVNwindow* window, float rx, float ry, float gx, float gy, float bx, float by, float wx, float wy, float max_lum,
                                    float min_lum) {
    be::Window* w = be::host_of<be::Window>(window);
    if (!w) return;
    const float v[10] = {rx, ry, gx, gy, bx, by, wx, wy, max_lum, min_lum};
    {
        std::lock_guard<std::mutex> lk(w->lock);
        std::memcpy(w->hdr.display, v, sizeof v);
        w->hdr.has_display = true;
    }
    extras::hdr_note_window_hdr(-1, v, nullptr);
}

void nvnWindowGetHdrDisplayMetadata(const NVNwindow* window, float* rx, float* ry, float* gx, float* gy, float* bx, float* by, float* wx, float* wy,
                                    float* max_lum, float* min_lum) {
    const be::Window* w = be::host_of<be::Window>(window);
    float* out[10] = {rx, ry, gx, gy, bx, by, wx, wy, max_lum, min_lum};
    for (int i = 0; i < 10; ++i)
        if (out[i]) *out[i] = w ? w->hdr.display[i] : 0.0f;
}

void nvnWindowSetHdrContentMetadata(NVNwindow* window, float max_cll, float max_fall) {
    be::Window* w = be::host_of<be::Window>(window);
    if (!w) return;
    {
        std::lock_guard<std::mutex> lk(w->lock);
        w->hdr.content[0] = max_cll;
        w->hdr.content[1] = max_fall;
        w->hdr.has_content = true;
    }
    const float c[2] = {max_cll, max_fall};
    extras::hdr_note_window_hdr(-1, nullptr, c);
}

void nvnWindowGetHdrContentMetadata(const NVNwindow* window, float* max_cll, float* max_fall) {
    const be::Window* w = be::host_of<be::Window>(window);
    if (max_cll) *max_cll = w ? w->hdr.content[0] : 0.0f;
    if (max_fall) *max_fall = w ? w->hdr.content[1] : 0.0f;
}

// ---- loader hooks (no-ops) ----------------------------------------------------------------------------------------------
void nvnLoadCProcs(NVNdevice*, void*) {}
void nvnSetExternalDebuggerEnabledNVX(NVNboolean) {}

}  // namespace

void register_api_device() {
    // device
    NVN_REG(nvnDeviceInitialize);
    NVN_REG(nvnDeviceFinalize);
    NVN_REG(nvnDeviceSetDebugLabel);
    NVN_REG(nvnDeviceSetAutomaticCheckpointsEnable);
    NVN_REG(nvnDeviceSetAutomaticCheckpointsMask);
    NVN_REG(nvnDeviceSetAutomaticCheckpointsSamplingInterval);
    NVN_REG(nvnDeviceSetAutomaticCheckpointsByDebugGroup);
    NVN_REG(nvnDeviceSetCheckpointCallStacksEnable);
    NVN_REG(nvnDeviceSetCheckpointMaxCallStacksDepth);
    NVN_REG(nvnDeviceGetInteger);
    NVN_REG(nvnDeviceGetCurrentTimestampInNanoseconds);
    NVN_REG(nvnDeviceSetIntermediateShaderCache);
    NVN_REG(nvnDeviceGetTextureHandle);
    NVN_REG(nvnDeviceGetTexelFetchHandle);
    NVN_REG(nvnDeviceGetImageHandle);
    NVN_REG(nvnDeviceInstallDebugCallback);
    NVN_REG(nvnDeviceGenerateDebugDomainId);
    NVN_REG(nvnDeviceSetWindowOriginMode);
    NVN_REG(nvnDeviceSetDepthMode);
    NVN_REG(nvnDeviceRegisterFastClearColor);
    NVN_REG(nvnDeviceRegisterFastClearColori);
    NVN_REG(nvnDeviceRegisterFastClearColorui);
    NVN_REG(nvnDeviceRegisterFastClearDepth);
    NVN_REG(nvnDeviceGetWindowOriginMode);
    NVN_REG(nvnDeviceGetDepthMode);
    NVN_REG(nvnDeviceGetTimestampInNanoseconds);
    NVN_REG(nvnDeviceApplyDeferredFinalizes);
    NVN_REG(nvnDeviceFinalizeCommandHandle);
    NVN_REG(nvnDeviceWalkDebugDatabase);
    NVN_REG(nvnDeviceGetSeparateTextureHandle);
    NVN_REG(nvnDeviceGetSeparateSamplerHandle);
    NVN_REG(nvnDeviceIsExternalDebuggerAttached);
    // queue
    NVN_REG(nvnQueueInitialize);
    NVN_REG(nvnQueueFinalize);
    NVN_REG(nvnQueueSetDebugLabel);
    NVN_REG(nvnQueueSubmitCommands);
    NVN_REG(nvnQueueFlush);
    NVN_REG(nvnQueueFinish);
    NVN_REG(nvnQueuePresentTexture);
    NVN_REG(nvnQueueAcquireTexture);
    NVN_REG(nvnQueueGetError);
    NVN_REG(nvnQueueGetTotalCommandMemoryUsed);
    NVN_REG(nvnQueueGetTotalControlMemoryUsed);
    NVN_REG(nvnQueueGetTotalComputeMemoryUsed);
    NVN_REG(nvnQueueResetMemoryUsageCounts);
    NVN_REG(nvnQueueFenceSync);
    NVN_REG(nvnQueueWaitSync);
    // sync
    NVN_REG(nvnSyncInitialize);
    NVN_REG(nvnSyncFinalize);
    NVN_REG(nvnSyncCreateGLSync);
    NVN_REG(nvnSyncInitializeFromFencedGLSync);
    NVN_REG(nvnSyncSetDebugLabel);
    NVN_REG(nvnSyncWait);
    // event
    NVN_REG(nvnEventInitialize);
    NVN_REG(nvnEventFinalize);
    NVN_REG(nvnEventGetValue);
    NVN_REG(nvnEventSignal);
    NVN_REG(nvnEventGetMemoryOffset);
    NVN_REG(nvnEventGetMemoryPool);
    // window
    NVN_REG(nvnWindowInitialize);
    NVN_REG(nvnWindowFinalize);
    NVN_REG(nvnWindowSetDebugLabel);
    NVN_REG(nvnWindowAcquireTexture);
    NVN_REG(nvnWindowGetNativeWindow);
    NVN_REG(nvnWindowGetPresentInterval);
    NVN_REG(nvnWindowSetPresentInterval);
    NVN_REG(nvnWindowSetCrop);
    NVN_REG(nvnWindowGetCrop);
    NVN_REG(nvnWindowGetNumTextures);
    NVN_REG(nvnWindowGetNumActiveTextures);
    NVN_REG(nvnWindowSetNumActiveTextures);
    NVN_REG(nvnWindowSetHdrDisplayMetadata);
    NVN_REG(nvnWindowGetHdrDisplayMetadata);
    NVN_REG(nvnWindowSetHdrContentMetadata);
    NVN_REG(nvnWindowGetHdrContentMetadata);
    // loader hooks
    NVN_REG(nvnLoadCProcs);
    NVN_REG(nvnSetExternalDebuggerEnabledNVX);
}

}  // namespace nxrt::nvn
