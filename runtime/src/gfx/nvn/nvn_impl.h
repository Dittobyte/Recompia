// SPDX-License-Identifier: GPL-3.0-or-later
// Registration of the NVN implementations (S4d). Each family of entry points lives in its own api_*.cpp and exposes
// one register function, which calls NVN_REG (nvn_abi.h) for every function it implements.
#pragma once
#include "nvn_abi.h"
#include "nvn_decoded.h"

#include <cstdint>

namespace nxrt::nvn {

// Plain-data families (builders, state objects, samplers, texture views): api_*.cpp, no GPU involved.
void register_api_builders();       // DeviceBuilder, QueueBuilder, MemoryPoolBuilder, BufferBuilder, WindowBuilder, EventBuilder
void register_api_sampler();        // SamplerBuilder, Sampler
void register_api_texture_builder();// TextureBuilder, TextureView
void register_api_blend_color();    // BlendState, ColorState, ChannelMaskState
void register_api_vertex();         // VertexAttribState, VertexStreamState (the reference family)
void register_api_depth_poly_ms();  // DepthStencilState, PolygonState, MultisampleState

// Command buffer: lifecycle and memory bookkeeping (api_cmdbuf.cpp), recorders of the state and bind commands (api_cmd_state.cpp)
// and of draws, clears, copies, compute, counters, sync (api_cmd_work.cpp). All of them only record; no GPU involved.
void register_api_cmdbuf();
void register_api_cmd_state();
void register_api_cmd_work();

// Host-side families that talk to the GPU layer only through nvn_gpu.h.
void register_api_device();         // Device, Queue, Sync, Event, Window (api_device.cpp)
void register_api_memory();         // MemoryPool, Buffer, TexturePool, SamplerPool (api_memory.cpp)
void register_api_texture();        // Texture and the builder functions that need the layout (api_texture.cpp)
void register_api_program();        // Program (api_program.cpp)

// Registers every implementation above; called by install_backend(). Idempotent.
void register_all_impls();

// [nvn] gpu_overlap (api_device.cpp): the serial a blocking nvnSyncWait for serial waits for, given the serial the thread's previous one
// put off (*deferred, updated): that older one when there is one, else serial itself.
uint64_t gpu_overlap_target(uint64_t* deferred, uint64_t serial);
// The same with the read-back guard: a full wait for serial (*forced) when guard_serial (the newest submission with a CPU-readable GPU
// result) is newer than the older target.
uint64_t gpu_overlap_guarded(uint64_t* deferred, uint64_t serial, uint64_t guard_serial, bool* forced);
// [nvn] sync_census (api_device.cpp): the game's CPU reads of GPU results, counted for the 10 s census line; and every submission's serial
// with its lists' CmdList::gpu_out (also feeds the gpu_overlap read-back guard, census or not).
enum CensusReader { kCensusEventGet, kCensusPoolInvalidate, kCensusBufferInvalidate, kCensusReadTexels, kCensusInvalidateTexels, kCensusQueueFinish, kCensusReaders };
void sync_census_reader(int what);
void sync_census_submit(uint64_t serial, uint32_t gpu_out);

}  // namespace nxrt::nvn
