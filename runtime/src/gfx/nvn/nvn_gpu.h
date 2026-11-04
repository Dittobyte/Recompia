// SPDX-License-Identifier: GPL-3.0-or-later
// The boundary between the NVN entry points (host side, api_*.cpp) and the GPU back end (render thread, nvn_gpu*.cpp,
// nvn_replay.cpp). The api files only use the functions below; they never include Vulkan. nvn_gpu_stub.cpp implements the same
// functions without a GPU (a serial counter and nothing else) so the api files can be unit-tested on their own.
#pragma once
#include <cstdint>
#include <vector>

#include "nvn_cmd.h"
#include "nvn_core.h"

namespace nxrt::nvn::be::gpu {

// True when a Vulkan back end is running (install_backend was called with a device). The stub reports false.
bool active();
// True when the Vulkan back end can show debug labels (VK_EXT_debug_utils): the debug group commands are recorded only then. The stub reports false.
bool debug_labels();

// ---- submission --------------------------------------------------------------------------------------------------------
// Replays the lists on the render thread, in order, and returns when the commands are recorded into Vulkan (not when the GPU
// has run them). Returns the serial of the submission: the GPU timeline value that is reached when it has completed.
uint64_t submit(const std::vector<Ref<CmdList>>& lists);
// Submits whatever is pending (nothing is pending in this design: submit() always submits) and returns the last serial.
uint64_t flush();
// Waits until every submission so far has completed on the GPU and its write-backs are visible to the CPU.
void finish();
uint64_t last_serial();
// [nvn] sync_census: who asked for a serial that was still in the frame batch (submit_batch = frame) and so cut it short (FlushReason
// kFlushWanted). The source that first set the request is charged when the render thread flushes.
enum WantSource : int {
    kWantPoll,          // nvnSyncWait with timeout 0 (or serial_done): the game asked "done yet?"
    kWantSyncWait,      // nvnSyncWait with a timeout above 0: a game thread blocks on it
    kWantComputeOut,    // compute out copy-back (nvn_gpu_pool.cpp): the CPU reads a compute result from the pool
    kWantLowLat,        // the low-latency GPU wait (lowlat.h) at the frame boundary
    kWantPollLate,      // [nvn] flush_defer: a deferred poll's grace ran out (flushed by a later poll or by the render thread)
    kWantSources
};
// Waits for `serial` to complete (timeout_ns: 0 poll, UINT64_MAX forever). True when it did. `src`: census attribution (timeout 0 counts
// as a poll whatever src says).
bool wait_serial(uint64_t serial, uint64_t timeout_ns, WantSource src = kWantSyncWait);
// True when `serial` completed. Otherwise asks the render thread to flush it if it still sits in the frame batch; with [nvn] flush_defer
// a poll (src kWantPoll) does not ask at once (see nvn_gpu.cpp, poll_wants).
bool serial_done(uint64_t serial, WantSource src = kWantPoll);
// [nvn] sync_census: why Vulkan submissions ended. Counters only grow; `presents` is the render thread's present count.
enum FlushReason : int {
    kFlushBatchMax,        // the batch reached submit_batch N
    kFlushRenderIdle,      // render thread ran out of work (submit_batch off / N)
    kFlushWanted,          // a game thread polled or waited for a serial still in the batch (submit_batch frame/adaptive)
    kFlushStop,            // shutdown
    kFlushWaitBlocking,    // the render thread itself waits for a serial (finish, read-back, gpu_done)
    kFlushDebug,           // unsignalled debug submission
    kFlushSparseBind,      // sparse bind queue submit
    kFlushPresentNoBatch,  // present without a merged batch
    kFlushPresentMerged,   // the batch went with the present's own submission
    kFlushReasons
};
void census_flush_counts(uint64_t out[kFlushReasons], uint64_t* presents);
// [nvn] sync_census: kFlushWanted flushes by WantSource; flush_defer: deferred poll episodes, of them ended by their grace (late), polls
// answered "not yet" without a flush request. Counters only grow.
struct DeferCounts { uint64_t episodes, late, polls_deferred; };
void census_want_counts(uint64_t out[kWantSources], DeferCounts* d);
bool flush_defer_on();

// Window: texture `index` of the window is shown (after the submissions already made). The call returns when the frame has
// been handed to the swapchain; it honours the shell's frame limiter.
void present(Window* window, int index);

// ---- resources (called from destructors and finalizers, any thread) --------------------------------------------------------
void destroy_texture_gpu(TexGpu* t);          // the Vulkan image of a finalized texture; deferred until the GPU is done with it
void destroy_pool_gpu(PoolGpu* p);
// The game finalized t (or initialized its NVNtexture again): its image goes now, deferred until the GPU is done with it, although a texture
// pool entry may keep the object alive until the game registers another texture at that id. The console's pool entry is a descriptor that
// does not own the texture; ACNH finalizes ~300 textures a second and leaves most of them in its 8192-entry pool. Should the object be used
// again, the image is made again from its storage. Queued behind the submissions already made (they are replayed in order).
void release_texture_gpu(Texture* t);
// A pool was created: import it into Vulkan on a background thread so the first draw that uses it does not wait for the driver (the import
// pins the pages; it takes 10 to 80 ms). A no-op without a back end and for virtual pools.
void prefetch_pool(MemoryPool* p);
// A program got its shaders: queue the recorded pipelines that use exactly these shaders (nvn_prewarm.cpp). A no-op without a back end.
void prewarm_program_shaders(const ShaderInfo* const stages[6]);
// A command buffer was recorded with this program bound (nvn_gpl.cpp): the shader parts of its pipelines are compiled first. Any thread.
void program_bound(const ShaderInfo* const stages[6]);
// The CPU wrote texture memory (nvnMemoryPoolFlushMappedRange, nvnTextureWriteTexels ...): upload again before the next use.
void mark_texture_cpu_dirty(Texture* t);
// A texture is about to be sampled: it was put into a texture pool (nvnTexturePoolRegisterTexture / Image) or its handle was bound while a command
// list was recorded (nvnCommandBufferBindTexture*). Its upload data is prepared in the background (nvn_texprep.h) if the CPU wrote it. Any thread.
void texture_bound(Texture* t);
void texture_registered(Texture* t);   // the registration half of the above: only big textures are acted on

// The GPU image of a texture is copied back into the texture's storage in the game's memory in its block-linear layout (for
// nvnTextureReadTexels / CopyTextureToBuffer users that read render targets on the CPU). Waits for the GPU. False when the
// texture has no GPU image yet or cannot be read back.
bool download_texture(Texture* t);

// nvnMemoryPoolInvalidateMappedRange / nvnBufferInvalidateMappedRange: the CPU is about to read [addr, +size), which the GPU may have
// written. Compute results the back end holds in video memory there are copied back first (waits for the GPU). Any thread.
void cpu_will_read(uint64_t addr, uint64_t size);

// nvnDeviceSetWindowOriginMode / nvnDeviceSetDepthMode: the replay needs them to place viewports and the depth range.
void set_window_modes(int origin_mode, int depth_mode);

// ---- device facts for the api files ------------------------------------------------------------------------------------
uint64_t timestamp_ns();                       // nvnDeviceGetCurrentTimestampInNanoseconds

}  // namespace nxrt::nvn::be::gpu
