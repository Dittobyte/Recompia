// SPDX-License-Identifier: GPL-3.0-or-later
// Pokémon Pokopia, dedicated server: its log (pkp_server_log.cpp). One line per event, UTC time first, in a file of its own ([pkp]
// server_log) that an operator reads to follow a session; every line also goes to pkp.log with the tag "server", so either file tells it.
#pragma once
#include <string>

namespace nxrt::games::pkp::server_log {

// Appends to `path` from now on (created when missing); "" or a file that cannot be opened: pkp.log only (logged). Any thread.
void open(const std::string& path);
void close();
void line(const char* fmt, ...)
#if defined(__GNUC__) || defined(__clang__)
    __attribute__((format(printf, 1, 2)))
#endif
    ;

}  // namespace nxrt::games::pkp::server_log
