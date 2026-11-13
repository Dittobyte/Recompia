// SPDX-License-Identifier: GPL-3.0-or-later
// bsd EventFd objects (network_internal.h eventfd::): a 64-bit counter behind a descriptor, as Linux eventfd(2). Libraries that run
// their own poll loop (gRPC core's wakeup descriptor) make one at start and abort without it. Purely local: nothing reaches a network.
// Descriptors are 0x200..0x2FF, above the vsock table (0..127) and the co-op module's (0x100..0x11F).
#include "network_internal.h"

#include <chrono>
#include <condition_variable>

namespace nxrt::services::netsvc::eventfd {

namespace {

constexpr int kBase = 0x200, kCount = 0x100;
constexpr int kSemaphore = 1;                     // EFD_SEMAPHORE
constexpr int kBsdONonblock = 4;                  // FreeBSD O_NONBLOCK; vsock::kONonblock is Linux's 0x800: either is accepted
constexpr int16_t kPollIn = 0x1, kPollOut = 0x4, kPollNval = 0x20;

struct Obj {
    bool used = false, nonblock = false, semaphore = false;
    uint64_t count = 0;
};

struct Table {
    std::mutex mu;
    std::condition_variable cv;   // any counter became nonzero, or a descriptor was closed
    Obj objs[kCount];
};
Table& tab() {
    static Table t;
    return t;
}

Obj* find(Table& t, int fd) { return fd >= kBase && fd < kBase + kCount && t.objs[fd - kBase].used ? &t.objs[fd - kBase] : nullptr; }

}  // namespace

bool is(int fd) {
    Table& t = tab();
    std::lock_guard<std::mutex> lk(t.mu);
    return find(t, fd) != nullptr;
}

vsock::Ret create(uint64_t initial, int flags) {
    Table& t = tab();
    std::lock_guard<std::mutex> lk(t.mu);
    for (int i = 0; i < kCount; ++i) {
        if (t.objs[i].used) continue;
        t.objs[i] = Obj{true, (flags & (vsock::kONonblock | kBsdONonblock)) != 0, (flags & kSemaphore) != 0, initial};
        return {kBase + i, 0};
    }
    return {-1, vsock::kEmfile};
}

vsock::Ret close(int fd) {
    Table& t = tab();
    std::lock_guard<std::mutex> lk(t.mu);
    Obj* o = find(t, fd);
    if (!o) return {-1, vsock::kEbadf};
    *o = Obj{};
    t.cv.notify_all();
    return {0, 0};
}

vsock::Ret read(int fd, void* out, size_t n) {
    Table& t = tab();
    std::unique_lock<std::mutex> lk(t.mu);
    Obj* o = find(t, fd);
    if (!o) return {-1, vsock::kEbadf};
    if (n < 8 || !out) return {-1, vsock::kEinval};
    while (o->count == 0) {
        if (o->nonblock) return {-1, vsock::kEagain};
        t.cv.wait(lk);
        o = find(t, fd);
        if (!o) return {-1, vsock::kEbadf};
    }
    const uint64_t v = o->semaphore ? 1 : o->count;
    o->count -= v;
    std::memcpy(out, &v, 8);
    return {8, 0};
}

vsock::Ret write(int fd, const void* in, size_t n) {
    Table& t = tab();
    std::lock_guard<std::mutex> lk(t.mu);
    Obj* o = find(t, fd);
    if (!o) return {-1, vsock::kEbadf};
    if (n < 8 || !in) return {-1, vsock::kEinval};
    uint64_t v;
    std::memcpy(&v, in, 8);
    if (v == ~uint64_t{0}) return {-1, vsock::kEinval};
    o->count += v;
    t.cv.notify_all();
    return {8, 0};
}

vsock::Ret fcntl(int fd, int cmd, int arg) {
    Table& t = tab();
    std::lock_guard<std::mutex> lk(t.mu);
    Obj* o = find(t, fd);
    if (!o) return {-1, vsock::kEbadf};
    if (cmd == vsock::kFGetFl) return {o->nonblock ? vsock::kONonblock : 0, 0};
    if (cmd == vsock::kFSetFl) {
        o->nonblock = (arg & (vsock::kONonblock | kBsdONonblock)) != 0;
        return {0, 0};
    }
    return {-1, vsock::kEinval};
}

vsock::Ret poll(coop_pollfd* fds, size_t n, int timeout_ms) {
    Table& t = tab();
    std::unique_lock<std::mutex> lk(t.mu);
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms < 0 ? 0 : timeout_ms);
    for (;;) {
        int ready = 0;
        for (size_t i = 0; i < n; ++i) {
            fds[i].revents = 0;
            if (fds[i].fd < 0) continue;
            const Obj* o = find(t, fds[i].fd);
            if (!o) fds[i].revents = kPollNval;
            else {
                if ((fds[i].events & kPollIn) && o->count) fds[i].revents |= kPollIn;
                if (fds[i].events & kPollOut) fds[i].revents |= kPollOut;   // a counter can always take a write
            }
            if (fds[i].revents) ++ready;
        }
        if (ready || timeout_ms == 0) return {ready, 0};
        if (timeout_ms < 0) t.cv.wait(lk);
        else if (t.cv.wait_until(lk, deadline) == std::cv_status::timeout && std::chrono::steady_clock::now() >= deadline) timeout_ms = 0;
    }
}

}  // namespace nxrt::services::netsvc::eventfd
