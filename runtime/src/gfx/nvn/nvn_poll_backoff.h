// SPDX-License-Identifier: GPL-3.0-or-later
// [nvn] poll_backoff: the per-thread state that tells when a poll (nvnSyncWait with timeout 0) of a serial that is not done should wait a
// little on the GPU timeline before it answers, instead of answering at once. A run = not-done polls on one thread, each one at most
// `window_ns` after the end of the one before (any serial: a game that spins over two fences is still one run). The first `after` polls
// of a run answer at once, as without the key; the later ones back off. A done answer or a gap longer than the window ends the run.
// No locks, no clock of its own (the caller passes the time), so it can be unit-tested.
#pragma once
#include <cstdint>

namespace nxrt::nvn::be {

struct PollBackoff {
    uint32_t after = 8;                   // not-done polls of a run that answer at once
    uint64_t window_ns = 2'000'000;       // longest gap between two polls of one run
    uint64_t last_ns = 0;                 // end of the last not-done poll of the run
    uint32_t run = 0;                     // not-done polls in the current run

    // A poll found its serial not done at `now_ns`. True: this one backs off (call ended() when it has answered).
    bool not_done(uint64_t now_ns) {
        if (run != 0 && now_ns - last_ns > window_ns) run = 0;
        last_ns = now_ns;
        if (run < UINT32_MAX) ++run;
        return run > after;
    }
    // The poll answered at `now_ns` (after its back-off, if any): the gap to the next poll counts from here.
    void ended(uint64_t now_ns) { last_ns = now_ns; }
    // A poll found its serial done (at once or during its back-off): the run is over.
    void done() { run = 0; }
};

}  // namespace nxrt::nvn::be
