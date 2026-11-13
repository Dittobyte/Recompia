// SPDX-License-Identifier: GPL-3.0-or-later
// Pokémon Pokopia, dedicated server: its log (pkp_server_log.h). Lines are flushed one by one: a server that is killed keeps its last words.
#include "server/pkp_server_log.h"
#include "core/pkp_save_files.h"

#include <chrono>
#include <cstdarg>
#include <cstdio>
#include <ctime>
#include <fstream>
#include <mutex>

#include "nxrt/log.h"

namespace nxrt::games::pkp::server_log {
namespace {

struct File {
    std::mutex mu;
    std::ofstream out;
};
File& file() {
    static File f;
    return f;
}

// "2026-11-13T18:22:01Z"
void utc_now(char (&buf)[24]) {
    const std::time_t t = std::chrono::system_clock::to_time_t(std::chrono::system_clock::now());
    std::tm tm{};
#if defined(_WIN32)
    gmtime_s(&tm, &t);
#else
    gmtime_r(&t, &tm);
#endif
    std::strftime(buf, sizeof buf, "%Y-%m-%dT%H:%M:%SZ", &tm);
}

}  // namespace

void open(const std::string& path) {
    File& f = file();
    std::lock_guard<std::mutex> lk(f.mu);
    if (f.out.is_open()) f.out.close();
    if (path.empty()) return;
    f.out.open(save_files::from_u8(path), std::ios::app | std::ios::binary);
    if (!f.out) NXLOG_W("server", "the server log %s cannot be opened: its lines go to this log only", path.c_str());
}

void close() {
    File& f = file();
    std::lock_guard<std::mutex> lk(f.mu);
    if (f.out.is_open()) f.out.close();
}

void line(const char* fmt, ...) {
    char text[1024];
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(text, sizeof text, fmt, ap);
    va_end(ap);
    NXLOG_I("server", "%s", text);
    File& f = file();
    std::lock_guard<std::mutex> lk(f.mu);
    if (!f.out.is_open()) return;
    char when[24];
    utc_now(when);
    f.out << when << "  " << text << '\n';
    f.out.flush();
}

}  // namespace nxrt::games::pkp::server_log
