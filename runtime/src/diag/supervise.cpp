// SPDX-License-Identifier: GPL-3.0-or-later
// A process run under a supervisor (nxrt/supervise.h): its use of the machine and the way it gives up.
#include "nxrt/supervise.h"

#include <windows.h>
#include <psapi.h>

#include "nxrt/log.h"

namespace nxrt::supervise {

Usage usage() {
    Usage u;
    FILETIME created{}, exited{}, kernel_t{}, user_t{};
    if (GetProcessTimes(GetCurrentProcess(), &created, &exited, &kernel_t, &user_t)) {
        auto ticks = [](const FILETIME& f) { return (static_cast<uint64_t>(f.dwHighDateTime) << 32) | f.dwLowDateTime; };
        u.cpu_seconds = static_cast<double>(ticks(kernel_t) + ticks(user_t)) / 1e7;   // 100 ns units
    }
    PROCESS_MEMORY_COUNTERS_EX pm{};
    if (GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&pm), sizeof pm)) {
        u.working_set = pm.WorkingSetSize;
        u.private_bytes = pm.PrivateUsage;
    }
    SYSTEM_INFO si{};
    GetSystemInfo(&si);
    u.cpus = si.dwNumberOfProcessors ? si.dwNumberOfProcessors : 1;
    return u;
}

void give_up(int code, const char* why) {
    NXLOG_E("supervise", "giving up (exit code %d): %s", code, why ? why : "");
    log_flush();
    TerminateProcess(GetCurrentProcess(), static_cast<UINT>(code));
    ExitProcess(static_cast<UINT>(code));   // TerminateProcess of this process does not return; this keeps [[noreturn]] honest elsewhere
}

}  // namespace nxrt::supervise
