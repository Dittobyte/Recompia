// SPDX-License-Identifier: GPL-3.0-or-later
// [nvn] draw_contig: strict neighbour-only joining of contiguous indexed triangle draws.
// On by default on Android with an Adreno GPU. Off on Mali (Mali-G710 needs more GPU cycles per frame with it) and on the
// desktop (not measured). A/B name draw_contig, latched once per submission.
#include "nvn_replay_internal.h"
#include "nxrt/platform_facts.h"

#include <algorithm>
#include <bit>

namespace nxrt::nvn::be::gpu {
namespace replay {

bool g_fewer_contig = false;
uint32_t g_draws_joined = 1;
uint64_t g_fewer_total_draws = 0;

namespace {

nxrt::GaugeCounter g_gauge_contig_merged("nvn.cnt.draws_contig_merged");

bool g_copy_on = false;
uint64_t g_copy_cell = 512ull << 10;

struct PoolWindow {
    uint64_t max_bytes = 0;       // max contiguous bytes from addr within the pool and current cell (and chunk when single_chunk_ok)
    bool single_chunk_ok = false; // true iff resolve_read(addr, n) for any n <= max_bytes is guaranteed to hit one live lazy/copy chunk
};

// Resolves the pool cell window holding [addr, addr + bytes) without allocating any pool chunk or span.
bool pool_window_of(uint64_t addr, uint64_t bytes, PoolWindow* out) {
    if (!addr || !bytes) return false;
    const PoolHit hit = pool_lookup(addr);
    if (!hit.pool || hit.pool->is_virtual || !hit.pool->base) return false;
    uint64_t pbase = reinterpret_cast<uint64_t>(hit.pool->base);
    uint64_t psize = hit.pool->size;
    uint64_t cell = g_copy_cell;
    const PoolGpu* pg = hit.pool->gpu;
    if (pg) {
        if (pg->failed) return false;
        pbase = reinterpret_cast<uint64_t>(pg->base);
        psize = pg->size;
        cell = pg->stride ? pg->stride : pg->size;
    }
    if (g_copy_on) cell = std::min<uint64_t>(cell, g_copy_cell);
    if (!cell || addr < pbase) return false;
    const uint64_t off0 = addr - pbase;
    if (off0 >= psize) return false;
    const bool pow2 = (cell & (cell - 1)) == 0;
    const uint64_t c0 = pow2 ? (off0 >> std::countr_zero(cell)) : (off0 / cell);
    const uint64_t cell_rem = pow2 ? (cell - (off0 & (cell - 1))) : (cell - (off0 - c0 * cell));
    uint64_t max_bytes = std::min<uint64_t>(psize - off0, cell_rem);
    if (bytes > max_bytes) return false;

    // A lazy/copy pool has no mirror (mirror_for returns nullptr whenever pg->lazy is true), so resolve_read returns
    // resolve_in_pool directly. If cell c0 already holds a live, non-failed chunk covering off0, any range of length
    // <= min(max_bytes, x.off + x.size - off0) resolves to that exact single VkBuffer chunk with ok == true.
    bool single_chunk_ok = false;
    if (pg && pg->lazy && !pg->mirror && pg->stride && cell == pg->stride && c0 < pg->cell_ext.size()) {
        const int32_t e = pg->cell_ext[static_cast<size_t>(c0)];
        if (e >= 0 && static_cast<size_t>(e) < pg->ext.size()) {
            const PoolChunk& x = pg->ext[static_cast<size_t>(e)];
            if (x.buffer && !x.failed && off0 >= x.off && off0 < x.off + x.size) {
                max_bytes = std::min<uint64_t>(max_bytes, (x.off + x.size) - off0);
                if (bytes <= max_bytes) single_chunk_ok = true;
            }
        }
    }

    out->max_bytes = max_bytes;
    out->single_chunk_ok = single_chunk_ok;
    return true;
}

struct ContigStats {
    uint64_t on_frames = 0;
    uint64_t last_seen_present = 0;
    uint64_t joined_draws = 0;
    uint64_t joined_sub = 0;
    uint64_t runs = 0;

    void reset(uint64_t seen) {
        on_frames = 0;
        last_seen_present = seen;
        g_fewer_total_draws = 0;
        joined_draws = runs = 0;
    }
};
ContigStats g_st;
bool g_was_on = false;

void contig_log_flush(uint64_t now) {
    if (!g_st.on_frames) return;
    if (g_st.joined_draws) {
        const double f = static_cast<double>(g_st.on_frames);
        NXLOG_I(kTag,
                "draw_contig: %llu frames | draws/f: total=%.1f joined=%.1f (runs=%.1f) out=%.1f",
                static_cast<unsigned long long>(g_st.on_frames),
                g_fewer_total_draws / f, g_st.joined_draws / f, g_st.runs / f,
                (g_fewer_total_draws - g_st.joined_draws) / f);
    }
    g_st.reset(now);
}

void flush_gauge_sub() {
    if (g_st.joined_sub) {
        g_gauge_contig_merged.add(static_cast<int64_t>(g_st.joined_sub));
        g_st.joined_sub = 0;
    }
}

}  // namespace

void fewer_begin_submit() {
    flush_gauge_sub();
    g_copy_on = pool_copy_on();
    g_copy_cell = g_copy_on ? pool_copy_cell() : (512ull << 10);
    static const bool cfg = nxrt::config_get_bool("nvn", "draw_contig", facts::kPhone && device().properties().vendorID == 0x5143);
    const bool on = nxrt::diag::ab("draw_contig", cfg);
    g_fewer_contig = on;
    if (on) {
        const uint64_t now = counters().presents.load(std::memory_order_relaxed);
        if (!g_was_on) {
            g_st.reset(now);
        } else if (now != g_st.last_seen_present) {
            g_st.last_seen_present = now;
            if (++g_st.on_frames >= 1800) contig_log_flush(now);
        }
    } else if (g_was_on) {
        if (g_st.on_frames >= 30) contig_log_flush(0);
        else g_st.reset(0);
    }
    g_was_on = on;
}

void fewer_shutdown() {
    flush_gauge_sub();
    if (g_was_on && g_st.on_frames >= 30) contig_log_flush(0);
    else g_st.reset(0);
    g_was_on = false;
    g_fewer_contig = false;
}

bool draw_contig_try(RecordReader& r, P_DrawElements* out) {
    // Caller (draw_contig_candidate) already verified non-empty p0, S.render_enable, adjacent DrawElements p1,
    // TRIANGLES, instance_count == 1, U16/U32 index type, matching base_vertex/base_instance, and contiguous address,
    // and counted p0 in g_fewer_total_draws.
    const P_DrawElements& p0 = r.payload<P_DrawElements>();
    if ((p0.count % 3) != 0) return false;

    RecordReader q = r;
    if (!q.next() || q.op() != Op::DrawElements) return false;
    const P_DrawElements& p1 = q.payload<P_DrawElements>();
    if ((p1.count % 3) != 0) return false;

    const uint32_t isz = p0.type == NVN_INDEX_TYPE_UNSIGNED_SHORT ? 2u : 4u;
    const uint64_t p0_bytes = static_cast<uint64_t>(p0.count) * isz;

    // Safety guards: active query, XFB, trace, primitive restart, GS/tess, feedback loop, square-quad, PrimitiveId/DrawIndex.
    if (g_trace || g_trace_hooks || key_check_on() || g_xfb.active ||
        g_q.occ_active >= 0 || g_q.cw[0].active >= 0 || g_q.cw[1].active >= 0 ||
        S.prim_restart || !S.stage[kVertex] || S.stage[kGeometry] || S.stage[kTessCtl] || S.stage[kTessEval])
        return false;

    const ShaderInfo* stages[6] = {S.stage[kVertex], S.stage[kFragment], nullptr, nullptr, nullptr, nullptr};
    const ProgLayout* pl = g_cmd.pl;
    if (!pl || !std::equal(std::begin(stages), std::end(stages), g_cmd.pl_stages)) {
        pl = prog_layout_rt(stages);
        g_cmd.pl = pl;
        std::copy(std::begin(stages), std::end(stages), g_cmd.pl_stages);
        g_cmd.fs_square = -1;
    }
    if (!pl || samples_colour_target_cached(*pl) || is_square_quad_fs(*pl, S.stage[kFragment]) || prog_reads_prim_or_draw_id(*pl, stages))
        return false;

    PoolWindow win;
    if (!pool_window_of(p0.index_address, p0_bytes, &win) ||
        (out_any() && out_overlaps(p0.index_address, p0_bytes)))
        return false;

    uint64_t total_count = p0.count;
    uint64_t cur_end = p0.index_address + p0_bytes;
    uint32_t merged = 1;
    RecordReader last_taken = r;
    BufRef br0{};
    bool have_br0 = false;

    const P_DrawElements* cur_p = &p1;
    for (;;) {
        const uint64_t p_bytes = static_cast<uint64_t>(cur_p->count) * isz;
        const uint64_t new_total = total_count + cur_p->count;
        const uint64_t new_bytes = new_total * isz;
        if (new_total > UINT32_MAX || new_bytes > win.max_bytes ||
            (out_any() && out_overlaps(cur_p->index_address, p_bytes)))
            break;

        if (!win.single_chunk_ok) {
            if (!have_br0) {
                PoolReasonScope pr_(kReasonIndex);
                br0 = resolve_read(p0.index_address, p0_bytes, kReadIndex);
                have_br0 = true;
            }
            if (!br0.ok || new_bytes > br0.avail) break;
        }

        total_count = new_total;
        cur_end += p_bytes;
        ++merged;
        last_taken = q;
        if (!q.next() || q.op() != Op::DrawElements) break;
        const P_DrawElements& p = q.payload<P_DrawElements>();
        if (p.index_address != cur_end) break;
        if (p.mode != p0.mode || p.type != p0.type || p.count == 0 || (p.count % 3) != 0) break;
        if (p.instance_count != 1 || p.base_vertex != p0.base_vertex || p.base_instance != p0.base_instance) break;
        cur_p = &p;
    }

    if (merged < 2) return false;

    if (!win.single_chunk_ok) {
        // Verify the full joined index range resolves into the same VkBuffer and copied window,
        // and that pcopy_touch covers every page of the joined range.
        PoolReasonScope pr_(kReasonIndex);
        const uint64_t full_bytes = total_count * isz;
        const BufRef br_full = resolve_read(p0.index_address, full_bytes, kReadIndex);
        if (!br_full.ok || br_full.buffer != br0.buffer || br_full.offset != br0.offset || br_full.avail < full_bytes)
            return false;
    }

    r = last_taken;
    g_draws_joined = merged;
    *out = p0;
    out->count = static_cast<uint32_t>(total_count);
    g_fewer_total_draws += (merged - 1);
    g_st.joined_draws += (merged - 1);
    g_st.joined_sub += (merged - 1);
    ++g_st.runs;
    return true;
}

}  // namespace replay
}  // namespace nxrt::nvn::be::gpu
