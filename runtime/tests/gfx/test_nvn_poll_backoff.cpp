// SPDX-License-Identifier: GPL-3.0-or-later
// [nvn] poll_backoff (be::PollBackoff, nvn_poll_backoff.h): which not-done polls of a run back off. The first `after` answer at once; a
// done answer or a gap longer than the window starts a new run; the gap counts from the end of the last poll (after its back-off).
#include "nvn_poll_backoff.h"
#include "test_framework.h"
NXTEST_GROUP(gfx_nvn_poll_backoff)

using nxrt::nvn::be::PollBackoff;

namespace {
PollBackoff make(uint32_t after, uint64_t window_ns) {
    PollBackoff b;
    b.after = after;
    b.window_ns = window_ns;
    return b;
}
}  // namespace

NXTEST(first_k_polls_answer_at_once) {
    PollBackoff b = make(3, 1000);
    CHECK(!b.not_done(100));
    CHECK(!b.not_done(200));
    CHECK(!b.not_done(300));
    CHECK(b.not_done(400));
    CHECK(b.not_done(500));
}

NXTEST(done_ends_the_run) {
    PollBackoff b = make(2, 1000);
    CHECK(!b.not_done(100));
    CHECK(!b.not_done(200));
    CHECK(b.not_done(300));
    b.done();
    CHECK(!b.not_done(400));
    CHECK(!b.not_done(500));
    CHECK(b.not_done(600));
}

NXTEST(gap_longer_than_window_ends_the_run) {
    PollBackoff b = make(1, 1000);
    CHECK(!b.not_done(100));
    CHECK(b.not_done(200));
    CHECK(!b.not_done(5000));    // 4800 ns after the last: a new run
    CHECK(b.not_done(5500));
}

NXTEST(gap_counts_from_end_of_backoff) {
    PollBackoff b = make(1, 1000);
    CHECK(!b.not_done(0));
    CHECK(b.not_done(500));
    b.ended(10000);              // the back-off itself took 9.5 us
    CHECK(b.not_done(10800));    // 800 ns after its end: same run, backs off again
}

NXTEST(after_zero_backs_off_from_the_first) {
    PollBackoff b = make(0, 1000);
    CHECK(b.not_done(10));
}

NXTEST(gap_exactly_window_is_same_run) {
    PollBackoff b = make(1, 1000);
    CHECK(!b.not_done(0));
    CHECK(b.not_done(1000));
}
