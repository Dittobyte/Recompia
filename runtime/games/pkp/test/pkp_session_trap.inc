// LOCAL RE PROBE, never committed: write trap on GameMgr+0x90 (session byte). On with NXRT_PKP_SESSIONTRAP=<out file>.
#include <windows.h>
#include <mutex>
#include <string>
#include <unordered_map>
#include "nxrt/diag.h"
#include "nxrt/dispatch.h"
#include "nxrt/memory.h"
#include "nxrt/log.h"
#include <atomic>
#include <cstdio>
#include <cstring>
#include <cstdlib>

namespace sess_trap {
uint64_t g_lo = 0, g_page = 0;
std::atomic<bool> g_armed{false};
std::atomic<uint64_t> g_frame{0};
thread_local uint64_t t_pending = 0;
struct Hit { uint64_t count = 0, first = 0, last = 0, fn = 0, rip = 0; uint8_t before = 0; uint64_t lr[14] = {}; uint64_t x[9] = {}; };
std::mutex g_lock;
std::unordered_map<uint64_t, Hit> g_hits;
std::string g_out;

LONG CALLBACK on_exc(EXCEPTION_POINTERS* e) {
    const DWORD code = e->ExceptionRecord->ExceptionCode;
    if (code == EXCEPTION_ACCESS_VIOLATION && g_armed.load() && e->ExceptionRecord->NumberParameters >= 2 &&
        e->ExceptionRecord->ExceptionInformation[0] == 1) {
        const uint64_t a = e->ExceptionRecord->ExceptionInformation[1];
        const uint64_t page = a & ~0xfffull;
        if (page != g_page) return EXCEPTION_CONTINUE_SEARCH;
        if (a >= g_lo - 4 && a < g_lo + 1) {
            ::Ctx* c = nxrt::diag_thread_ctx();
            std::lock_guard<std::mutex> lk(g_lock);
            uint64_t key = e->ContextRecord->Rip;
            uint64_t lr0 = c ? c->x[30] : 0;
            key ^= lr0 << 1;
            Hit& h = g_hits[key];
            if (!h.count) {
                h.first = g_frame.load();
                h.rip = e->ContextRecord->Rip;
                h.fn = nxrt::guest_function_of(h.rip);
                h.before = *reinterpret_cast<uint8_t*>(g_lo);
                if (c) {
                    h.lr[0] = c->x[30];
                    uint64_t fp = c->x[29];
                    for (int i = 1; i < 14 && fp > 0x1000000000ull && nxrt::mem::is_mapped(fp, 16); ++i) {
                        h.lr[i] = *reinterpret_cast<uint64_t*>(fp + 8);
                        fp = *reinterpret_cast<uint64_t*>(fp);
                    }
                    for (int i = 0; i < 9; ++i) h.x[i] = c->x[i];
                }
            }
            h.count++;
            h.last = g_frame.load();
        }
        DWORD old;
        VirtualProtect(reinterpret_cast<void*>(page), 0x1000, PAGE_READWRITE, &old);
        t_pending = page;
        e->ContextRecord->EFlags |= 0x100;
        return EXCEPTION_CONTINUE_EXECUTION;
    }
    if (code == EXCEPTION_SINGLE_STEP && t_pending) {
        DWORD old;
        if (g_armed.load()) VirtualProtect(reinterpret_cast<void*>(t_pending), 0x1000, PAGE_READONLY, &old);
        t_pending = 0;
        return EXCEPTION_CONTINUE_EXECUTION;
    }
    return EXCEPTION_CONTINUE_SEARCH;
}

void dump(uint64_t base) {
    FILE* f = std::fopen(g_out.c_str(), "wb");
    if (!f) return;
    std::lock_guard<std::mutex> lk(g_lock);
    for (auto& [k, h] : g_hits) {
        auto rel = [&](uint64_t v) { return (unsigned long long)(v >= base && v < base + 0x10000000 ? v - base : v); };
        std::fprintf(f, "count %llu first %llu last %llu fn 0x%llx before %02x x0..8", (unsigned long long)h.count, (unsigned long long)h.first,
                     (unsigned long long)h.last, rel(h.fn), h.before);
        for (uint64_t v : h.x) std::fprintf(f, " %llx", rel(v));
        std::fprintf(f, " | lr");
        for (uint64_t v : h.lr) if (v) std::fprintf(f, " 0x%llx", rel(v));
        std::fprintf(f, "\n");
    }
    std::fclose(f);
}

void frame(uint64_t base) {
    static int state = -1;
    static uint8_t last = 0xff;
    if (state < 0) {
        const char* d = std::getenv("NXRT_PKP_SESSIONTRAP");
        state = d && *d ? 1 : 0;
        if (state) g_out = d;
    }
    if (!state) return;
    const uint64_t f = g_frame.fetch_add(1) + 1;
    uint64_t gm = 0;
    std::memcpy(&gm, reinterpret_cast<void*>(base + 0x3561710), 8);
    if (!gm) return;
    const uint8_t now = *reinterpret_cast<uint8_t*>(gm + 0x90);
    if (now != last) { NXLOG_I("tt", "session trap: GM+0x90 %02x -> %02x at frame %llu", last, now, (unsigned long long)f); last = now; }
    if (!g_armed.load()) {
        g_lo = gm + 0x90;
        g_page = g_lo & ~0xfffull;
        AddVectoredExceptionHandler(1, on_exc);
        DWORD old;
        VirtualProtect(reinterpret_cast<void*>(g_page), 0x1000, PAGE_READONLY, &old);
        g_armed.store(true);
        NXLOG_I("tt", "session trap: armed GM=%llx", (unsigned long long)gm);
    } else {
        DWORD old;
        VirtualProtect(reinterpret_cast<void*>(g_page), 0x1000, PAGE_READONLY, &old);
    }
    if (f % 300 == 0) dump(base);
}
}  // namespace sess_trap
