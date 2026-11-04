// FLAGS:
// EXPECT-INSN: mrs\s+x\d+,\s*CNTFRQ_EL0
// EXPECT-INSN: \bbl\s+0x
/* A register written from a runtime-answered MRS (guest_mrs; the game reads CNTPCT_EL0 this way) and kept in a
 * callee-saved register across a call. The locals pass once placed that write before the MRS's sync, so the reload
 * after it dropped the register from the dirty set: it was not stored before the next call and was reloaded stale
 * after it. The harness's guest_mrs answers CNTFRQ_EL0 with Unicorn's value (62.5 MHz). */
#include "t.h"

static volatile u64 g_seed = 0x13572468ace0bdf1ull;
static u64 ri;
static inline void put(u64 v) { if (ri < 400) results[ri++] = v; }

static inline u64 cntfrq(void) { u64 v; __asm__ volatile("mrs %0, cntfrq_el0" : "=r"(v)); return v; }

NOINLINE static u64 mix(u64 a) { return a * 0x9e3779b97f4a7c15ull ^ (a >> 29); }

/* the MRS value lives in x19..x28 across the call to mix */
NOINLINE static u64 keep_across(u64 s) {
    u64 d = cntfrq();
    u64 r = mix(s);
    return r + d * 0x1000001ull;
}

/* two values and a second call, so more than one register is live */
NOINLINE static u64 keep_two(u64 s) {
    u64 d = cntfrq();
    u64 e = s ^ d;
    u64 r = mix(s);
    r ^= mix(r + d);
    return r + e * 3 + d;
}

void test_main(void) {
    u64 s = g_seed;
    for (int i = 0; i < 16; i++) {
        put(keep_across(lcg(&s)));
        put(keep_two(lcg(&s)));
    }
}
