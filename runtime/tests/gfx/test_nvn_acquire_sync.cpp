// SPDX-License-Identifier: GPL-3.0-or-later
// [nvn] acquire_sync (be::WindowShown, nvn_core.h): the serial the sync of nvnWindowAcquireTexture is armed to. all = every submission
// queued so far; present = the cover of the last present of the acquired index; flip = the cover of the present after it. Never shown = 0
// (signalled); a present still queued for the render thread, a newest picture under flip, or a cover not queued yet fall back to all.
#include "nvn_core.h"
#include "test_framework.h"
NXTEST_GROUP(gfx_nvn_acquire_sync)

using nxrt::nvn::be::AcquireSync;
using nxrt::nvn::be::WindowShown;

namespace {
void present(WindowShown& w, int i, uint64_t cover) {
    w.note_queued(i);
    w.note_shown(i, cover, false);
}
}  // namespace

NXTEST(all_is_every_queued_submission) {
    WindowShown w;
    present(w, 0, 10);
    bool fb = true;
    CHECK(w.acquire_serial(AcquireSync::All, 0, 25, &fb) == 25);
    CHECK(!fb);
}

NXTEST(never_shown_is_signalled) {
    WindowShown w;
    present(w, 0, 10);
    bool fb = true;
    CHECK(w.acquire_serial(AcquireSync::Present, 1, 25, &fb) == 0);
    CHECK(!fb);
    CHECK(w.acquire_serial(AcquireSync::Flip, 2, 25, &fb) == 0);
    CHECK(!fb);
}

NXTEST(present_is_the_last_present_of_that_index) {
    WindowShown w;
    present(w, 0, 10);
    present(w, 1, 20);
    present(w, 0, 30);
    bool fb = true;
    CHECK(w.acquire_serial(AcquireSync::Present, 1, 35, &fb) == 20);
    CHECK(!fb);
    CHECK(w.acquire_serial(AcquireSync::Present, 0, 35, &fb) == 30);
    CHECK(!fb);
}

NXTEST(flip_is_the_present_after_it) {
    WindowShown w;
    present(w, 0, 10);
    present(w, 1, 20);
    present(w, 2, 30);
    bool fb = true;
    CHECK(w.acquire_serial(AcquireSync::Flip, 0, 35, &fb) == 20);
    CHECK(!fb);
    CHECK(w.acquire_serial(AcquireSync::Flip, 1, 35, &fb) == 30);
    CHECK(!fb);
    // the newest picture is still on the display: all
    CHECK(w.acquire_serial(AcquireSync::Flip, 2, 35, &fb) == 35);
    CHECK(fb);
}

NXTEST(a_present_still_queued_falls_back) {
    WindowShown w;
    present(w, 0, 10);
    w.note_queued(0);     // the render thread has not shown it yet
    bool fb = false;
    CHECK(w.acquire_serial(AcquireSync::Present, 0, 25, &fb) == 25);
    CHECK(fb);
    w.note_shown(0, 22, false);
    CHECK(w.acquire_serial(AcquireSync::Present, 0, 25, &fb) == 22);
    CHECK(!fb);
}

NXTEST(a_cover_not_queued_yet_falls_back) {
    WindowShown w;
    present(w, 0, 11);    // next_signal_serial after an unmerged present: nothing reserved after it yet
    bool fb = false;
    CHECK(w.acquire_serial(AcquireSync::Present, 0, 10, &fb) == 10);
    CHECK(fb);
    CHECK(w.acquire_serial(AcquireSync::Present, 0, 11, &fb) == 11);
    CHECK(!fb);
}

NXTEST(present_again_keeps_the_balance) {
    WindowShown w;
    present(w, 0, 10);
    present(w, 1, 20);
    w.note_shown(1, 21, true);   // shown once more by the render thread
    bool fb = true;
    CHECK(w.acquire_serial(AcquireSync::Present, 1, 30, &fb) == 21);
    CHECK(!fb);
    CHECK(w.acquire_serial(AcquireSync::Flip, 0, 30, &fb) == 20);
    CHECK(!fb);
}

NXTEST(older_than_the_ring_takes_the_oldest_kept) {
    WindowShown w;
    present(w, 0, 1);
    for (uint64_t n = 2; n <= 40; ++n) present(w, 1, n * 10);   // presents 2..40
    bool fb = true;
    // present 1 left the ring (16 kept: 25..40): the oldest kept one (25, cover 250) was submitted after it
    CHECK(w.acquire_serial(AcquireSync::Present, 0, 1000, &fb) == 250);
    CHECK(!fb);
    CHECK(w.acquire_serial(AcquireSync::Flip, 0, 1000, &fb) == 250);
    CHECK(!fb);
}

NXTEST(index_out_of_range_falls_back) {
    WindowShown w;
    bool fb = false;
    CHECK(w.acquire_serial(AcquireSync::Present, WindowShown::kMaxTextures, 7, &fb) == 7);
    CHECK(fb);
}
