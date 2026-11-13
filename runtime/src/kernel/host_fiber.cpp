// SPDX-License-Identifier: GPL-3.0-or-later
// Host fibers (host_fiber.h): Windows fibers, or ucontext on the POSIX targets.
#include "host_fiber.h"

#if defined(_WIN32)

#include <windows.h>

namespace nxrt::kernel {

namespace {
struct Start {
    HostFiberFn fn;
    void* arg;
};
VOID CALLBACK fiber_main(LPVOID p) {
    const Start s = *static_cast<Start*>(p);
    delete static_cast<Start*>(p);
    s.fn(s.arg);
}
}  // namespace

void* host_fiber_self() {
    if (!IsThreadAFiber()) return ConvertThreadToFiberEx(nullptr, FIBER_FLAG_FLOAT_SWITCH);
    return GetCurrentFiber();
}

void* host_fiber_create(size_t stack_bytes, HostFiberFn fn, void* arg) {
    auto* s = new Start{fn, arg};
    void* f = CreateFiberEx(64 * 1024, stack_bytes, FIBER_FLAG_FLOAT_SWITCH, fiber_main, s);   // stack_bytes is the reservation
    if (!f) delete s;
    return f;
}

void host_fiber_switch(void* to) { SwitchToFiber(to); }

void host_fiber_delete(void* fiber) { DeleteFiber(fiber); }

}  // namespace nxrt::kernel

#else

#include <sys/mman.h>
#include <ucontext.h>

namespace nxrt::kernel {

namespace {
struct Fiber {
    ucontext_t uc;
    void* stack = nullptr;
    size_t stack_bytes = 0;
    HostFiberFn fn = nullptr;
    void* arg = nullptr;
};
// The fiber running on this thread. Read through a function that is never inlined: a fiber may continue on another thread, and code
// that kept this thread's TLS address across a switch would use the wrong one.
thread_local Fiber t_root;
thread_local Fiber* t_current = nullptr;
__attribute__((noinline)) Fiber*& current() {
    if (!t_current) t_current = &t_root;
    return t_current;
}
void fiber_main(unsigned lo, unsigned hi) {
    auto* f = reinterpret_cast<Fiber*>((static_cast<unsigned long long>(hi) << 32) | lo);
    f->fn(f->arg);
}
}  // namespace

void* host_fiber_self() { return current(); }

void* host_fiber_create(size_t stack_bytes, HostFiberFn fn, void* arg) {
    void* stack = mmap(nullptr, stack_bytes, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (stack == MAP_FAILED) return nullptr;
    auto* f = new Fiber;
    f->stack = stack;
    f->stack_bytes = stack_bytes;
    f->fn = fn;
    f->arg = arg;
    getcontext(&f->uc);
    f->uc.uc_stack.ss_sp = stack;
    f->uc.uc_stack.ss_size = stack_bytes;
    f->uc.uc_link = nullptr;
    const auto p = reinterpret_cast<unsigned long long>(f);
    makecontext(&f->uc, reinterpret_cast<void (*)()>(fiber_main), 2, static_cast<unsigned>(p), static_cast<unsigned>(p >> 32));
    return f;
}

void host_fiber_switch(void* to) {
    Fiber* from = current();
    current() = static_cast<Fiber*>(to);
    swapcontext(&from->uc, &static_cast<Fiber*>(to)->uc);
}

void host_fiber_delete(void* fiber) {
    auto* f = static_cast<Fiber*>(fiber);
    if (f->stack) munmap(f->stack, f->stack_bytes);
    delete f;
}

}  // namespace nxrt::kernel

#endif
