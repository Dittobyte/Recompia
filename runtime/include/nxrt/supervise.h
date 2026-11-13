// SPDX-License-Identifier: GPL-3.0-or-later
// A process run unattended under a supervisor (systemd, a service manager, a script that restarts it): what it reports about itself and how
// it gives up so the supervisor starts it again. Nothing here knows a game; a game module's server mode calls it.
#pragma once
#include <cstdint>

namespace nxrt::supervise {

// This process's use of the machine since it started.
struct Usage {
    double cpu_seconds = 0;          // user + kernel time of every thread
    uint64_t working_set = 0;        // bytes resident
    uint64_t private_bytes = 0;      // bytes committed for this process alone
    uint32_t cpus = 1;               // logical processors of the machine (cpu_seconds per wall second, divided by this, is the share)
};
Usage usage();

// Ends the process with `code` (not 0, so a supervisor that restarts on failure does): logs `why` as an error, flushes the log, then ends
// at once without running the game's shutdown (a stuck game would hang it). Any thread.
[[noreturn]] void give_up(int code, const char* why);

}  // namespace nxrt::supervise
