// SPDX-License-Identifier: GPL-3.0-or-later
// Test tool (local probe branch only): the gRPC seam of the NPLN stand-in (pkp_npln_probe.h). Offsets in `main` of the 2.0.1 update, base
// 0x7100000000; from modding-docs/cloud-islands/GAMESYNC-RE.md section 7 (static reading, unverified at run time until this probe runs).
//
//   0x7101416330  grpc::Channel::CreateCall (Channel vtable 0x7103353ac8 slot 3; every stub calls it through the vtable). x8 = sret
//                 internal::Call (+0x10 = grpc_call*), x0 = Channel, x1 = RpcMethod* (+0 path char*, +8 type: 0 unary, 2 server stream,
//                 3 bidi), x2 = ClientContext, x3 = CompletionQueue.
//   0x7101624f54  CoreCodegen::grpc_call_start_batch (CoreCodegen vtable 0x7103385900 slot 33): x0 = CoreCodegen, x1 = grpc_call*,
//                 x2 = grpc_op[] (0x50 each: u32 op @0, data @0x10), x3 = count, x4 = tag. Returns grpc_call_error (0 OK).
// Both are reached only through call_indirect, so re-registering their guest addresses (nxrt::fn_register) takes them over for every
// caller with no re-lift. A call whose path starts "/nn.npln." is served here: its ops never reach gRPC core, so core never resolves or
// connects (and the runtime's DNS answers no lookup anyway: nothing can reach Nintendo). Completion is posted by calling the original
// start_batch with no ops and the same tag: core then only runs begin_op + end_op on the call's completion queue (0x710141c9f0).
// Stream reads with nothing to deliver are held and posted later, from the next batch or from the game frame (a thread that runs guest
// code: the callback path runs app code on the posting thread).
//
// grpc_op data used (V from FillOps 0x710167a12c): SEND_INITIAL_METADATA {count @0x10, grpc_metadata* @0x18}; SEND_MESSAGE
// {grpc_byte_buffer* @0x10}; RECV_MESSAGE {grpc_byte_buffer** @0x10}; RECV_STATUS_ON_CLIENT {metadata array* @0x10, status* @0x18,
// details grpc_slice* @0x20, const char** error string @0x28}. Byte buffers are read straight from memory (grpc_byte_buffer: type @8,
// raw.compression @0x10, raw.slice_buffer @0x18 {slices* @+8, count @+0x10, length @+0x20}; grpc_slice 0x20 bytes: refcount* @0, then
// {length @8, bytes* @0x10} or inlined {u8 length @8, bytes @9}) and built with CoreCodegen's own functions (slots 10 gpr_malloc,
// 11 gpr_free, 30 raw_byte_buffer_create, 49 slice_from_copied_buffer), so gRPC frees them as its own.
#include "test/pkp_npln_probe.h"
#include "test/pkp_npln_standin.h"
#include "core/pkp_guest.h"

#include <cstdlib>
#include <cstring>
#include <deque>
#include <filesystem>
#include <initializer_list>
#include <map>
#include <mutex>
#include <string>
#include <vector>

#include "nxrt/dispatch.h"
#include "nxrt/log.h"

namespace nxrt::games::pkp {

namespace {

constexpr const char* kTag = "pkp";

constexpr uint64_t kCreateCall = 0x1416330;
constexpr uint64_t kStartBatch = 0x1624f54;
constexpr uint64_t kCallInCallObj = 0x10;   // internal::Call: the grpc_call*
constexpr uint64_t kOpSize = 0x50, kOpData = 0x10;
constexpr uint32_t kSlotMalloc = 10, kSlotFree = 11, kSlotRawBufferCreate = 30, kSlotSliceFromCopied = 49;
enum : uint32_t { kOpSendMd = 0, kOpSendMsg = 1, kOpSendClose = 2, kOpRecvMd = 4, kOpRecvMsg = 5, kOpRecvStatus = 6 };
enum : uint32_t { kUnary = 0, kServerStream = 2, kBidi = 3 };

using guest::ok;
using guest::rd;
using guest::wr;

struct Held {                       // a batch whose completion waits for a server message or the stream's end
    uint64_t tag = 0;
    uint64_t recv_dst = 0;          // grpc_byte_buffer** of a RECV_MESSAGE, or 0
    uint64_t status = 0, details = 0, errstr = 0;   // RECV_STATUS_ON_CLIENT pointers, status == 0 if none
    uint64_t trailing = 0;          // its trailing grpc_metadata_array*
};

struct Call {
    std::string path;
    uint32_t type = 0;
    bool started = false;
    bool ended = false;             // no more messages: held reads get NULL, the held status gets OK
    bool end_when_drained = false;  // server stream fed from override files: end after them
    npln::Reply reply;              // unary
    bool replied = false;
    std::deque<std::string> outbox; // stream: server messages not yet read
    std::vector<Held> held;
};

struct State {
    std::mutex mu;
    bool installed = false, wanted = false;
    GuestFn orig_create = nullptr, orig_batch = nullptr;
    uint64_t create_addr = 0, batch_addr = 0;
    uint64_t codegen = 0;           // CoreCodegen* seen at the first served batch
    std::map<uint64_t, Call> calls; // grpc_call* -> call
};
State& st() {
    static State s;
    return s;
}

// Runs `fn` (a host function pointer or, with fn == nullptr, the guest function at `addr`) on `c` with the given argument registers,
// optional x8 (indirect result) and sp; restores the whole context and returns x0.
uint64_t run(::Ctx* c, GuestFn fn, uint64_t addr, std::initializer_list<uint64_t> args, uint64_t x8 = 0, uint64_t sp = 0) {
    const ::Ctx saved = *c;
    size_t i = 0;
    for (uint64_t a : args) c->x[i++] = a;
    if (x8) c->x[8] = x8;
    if (sp) c->x[31] = sp;
    if (fn) fn(c); else dispatch_call(c, addr);
    const uint64_t r = c->x[0];
    *c = saved;
    return r;
}

uint64_t codegen_fn(uint64_t codegen, uint32_t slot) { return rd<uint64_t>(rd<uint64_t>(codegen) + slot * 8ull); }

// Scratch space below the guest stack pointer for a call's indirect result, and the stack pointer to call with.
uint64_t scratch(::Ctx* c) { return (c->x[31] - 0x400) & ~uint64_t{0xf}; }

std::string read_cstr(uint64_t p, size_t max = 256) {
    std::string s;
    if (!ok(p, 1)) return s;
    for (size_t i = 0; i < max && ok(p + i, 1); ++i) {
        const char ch = rd<char>(p + i);
        if (!ch) break;
        s.push_back(ch);
    }
    return s;
}

bool read_slice(uint64_t sl, std::string& out) {
    if (!ok(sl, 0x20)) return false;
    uint64_t len, data;
    if (rd<uint64_t>(sl)) { len = rd<uint64_t>(sl + 8); data = rd<uint64_t>(sl + 0x10); }
    else { len = rd<uint8_t>(sl + 8); data = sl + 9; if (len > 23) return false; }
    if (len > (64u << 20) || (len && !ok(data, len))) return false;
    out.append(reinterpret_cast<const char*>(data), static_cast<size_t>(len));
    return true;
}

// The bytes of a raw grpc_byte_buffer; false if its layout does not check out (logged, so a wrong layout shows in the capture).
bool read_byte_buffer(uint64_t bb, std::string& out) {
    out.clear();
    if (!ok(bb, 0x40)) return false;
    const uint32_t type = rd<uint32_t>(bb + 8), comp = rd<uint32_t>(bb + 0x10);
    const uint64_t sb = bb + 0x18, slices = rd<uint64_t>(sb + 8), count = rd<uint64_t>(sb + 0x10), length = rd<uint64_t>(sb + 0x20);
    if (type != 0 || count > 4096 || length > (64u << 20) || (count && !ok(slices, count * 0x20))) {
        npln::log_line("byte buffer %llx: unexpected layout (type %u, count %llu, length %llu)", static_cast<unsigned long long>(bb), type,
                       static_cast<unsigned long long>(count), static_cast<unsigned long long>(length));
        return false;
    }
    for (uint64_t i = 0; i < count; ++i)
        if (!read_slice(slices + i * 0x20, out)) return false;
    if (out.size() != length || comp != 0) {
        npln::log_line("byte buffer %llx: %zu bytes read, length field %llu, compression %u", static_cast<unsigned long long>(bb), out.size(),
                       static_cast<unsigned long long>(length), comp);
        return out.size() == length;
    }
    return true;
}

// SEND_INITIAL_METADATA, logged best effort: the grpc_metadata stride is not settled statically, so the first stride whose keys all read
// as text is used.
void log_metadata(uint64_t md, uint64_t count) {
    if (!count || count > 64) return;
    for (uint64_t stride : {0x68ull, 0x60ull, 0x48ull, 0x50ull, 0x58ull}) {
        std::string line;
        bool good = true;
        for (uint64_t i = 0; i < count && good; ++i) {
            std::string k, v;
            good = read_slice(md + i * stride, k) && read_slice(md + i * stride + 0x20, v) && !k.empty();
            for (char ch : k) good = good && ch > 0x20 && ch < 0x7f;
            if (good) line += "  " + k + ": " + (k == "authorization" ? std::string("<redacted>") : v.substr(0, 120)) + "\n";
        }
        if (good) {
            npln::log_line("metadata (%llu, stride 0x%llx):\n%s", static_cast<unsigned long long>(count), static_cast<unsigned long long>(stride),
                           line.c_str());
            return;
        }
    }
    npln::log_line("metadata: %llu entries, layout not recognised", static_cast<unsigned long long>(count));
}

// A new grpc_byte_buffer holding `bytes`, made by gRPC's own allocator.
uint64_t make_byte_buffer(::Ctx* c, uint64_t codegen, const std::string& bytes) {
    const uint64_t sp = scratch(c), slice = sp + 0x100;
    const uint64_t n = bytes.size();
    const uint64_t mem = run(c, nullptr, codegen_fn(codegen, kSlotMalloc), {codegen, n ? n : 1}, 0, sp);
    if (!ok(mem, n ? n : 1)) return 0;
    if (n) std::memcpy(reinterpret_cast<void*>(mem), bytes.data(), n);
    std::memset(reinterpret_cast<void*>(slice), 0, 0x20);
    run(c, nullptr, codegen_fn(codegen, kSlotSliceFromCopied), {codegen, mem, n}, slice, sp);
    const uint64_t bb = run(c, nullptr, codegen_fn(codegen, kSlotRawBufferCreate), {codegen, slice, 1}, 0, sp);
    run(c, nullptr, codegen_fn(codegen, kSlotFree), {codegen, mem}, 0, sp);
    return bb;
}

// A slice holding a copy of `bytes`, made by gRPC (CoreCodegen slot 49), written to guest memory at `dst` (0x20 bytes).
void make_slice(::Ctx* c, uint64_t codegen, uint64_t dst, const std::string& bytes) {
    const uint64_t sp = scratch(c), mem = run(c, nullptr, codegen_fn(codegen, kSlotMalloc), {codegen, bytes.size() ? bytes.size() : 1}, 0, sp);
    std::memset(reinterpret_cast<void*>(dst), 0, 0x20);
    if (!ok(mem, 1)) return;
    if (!bytes.empty()) std::memcpy(reinterpret_cast<void*>(mem), bytes.data(), bytes.size());
    run(c, nullptr, codegen_fn(codegen, kSlotSliceFromCopied), {codegen, mem, bytes.size()}, dst, sp);
    run(c, nullptr, codegen_fn(codegen, kSlotFree), {codegen, mem}, 0, sp);
}

// Trailing metadata: one grpc-status-details-bin entry. grpc_metadata_array is {count, capacity, grpc_metadata*}; a grpc_metadata is
// 0x68 bytes {grpc_slice key, grpc_slice value, ...} (the stride log_metadata found in the game's own arrays). The entry array comes from
// gpr_malloc, which is what grpc_metadata_array_destroy frees; the two slices are not released by anyone (a probe-only leak).
void write_trailing(::Ctx* c, uint64_t codegen, uint64_t array, const std::string& details_bin) {
    if (details_bin.empty() || !ok(array, 0x18)) return;
    const uint64_t md = run(c, nullptr, codegen_fn(codegen, kSlotMalloc), {codegen, 0x68}, 0, scratch(c));
    if (!ok(md, 0x68)) return;
    std::memset(reinterpret_cast<void*>(md), 0, 0x68);
    make_slice(c, codegen, md, "grpc-status-details-bin");
    make_slice(c, codegen, md + 0x20, details_bin);
    wr<uint64_t>(array, 1);
    wr<uint64_t>(array + 8, 1);
    wr<uint64_t>(array + 0x10, md);
}

void write_status(::Ctx* c, uint64_t codegen, const Held& h, uint32_t code, const std::string& details) {
    if (ok(h.status, 4)) wr<uint32_t>(h.status, code);
    if (ok(h.details, 0x20)) {
        std::memset(reinterpret_cast<void*>(h.details), 0, 0x20);   // an empty slice (no refcount): unref is a no-op
        if (!details.empty()) {
            const uint64_t sp = scratch(c), mem = run(c, nullptr, codegen_fn(codegen, kSlotMalloc), {codegen, details.size()}, 0, sp);
            if (ok(mem, details.size())) {
                std::memcpy(reinterpret_cast<void*>(mem), details.data(), details.size());
                run(c, nullptr, codegen_fn(codegen, kSlotSliceFromCopied), {codegen, mem, details.size()}, h.details, sp);
                run(c, nullptr, codegen_fn(codegen, kSlotFree), {codegen, mem}, 0, sp);
            }
        }
    }
    if (ok(h.errstr, 8)) wr<uint64_t>(h.errstr, 0);
}

void post(::Ctx* c, uint64_t codegen, uint64_t call, uint64_t tag) {
    State& s = st();
    run(c, s.orig_batch, 0, {codegen, call, 0, 0, tag, 0});
}

// Delivers what the held batches wait for. Runs on a thread that runs guest code; the lock is never held across a guest call.
void flush(::Ctx* c) {
    State& s = st();
    struct Action { uint64_t call, tag, dst; std::string msg; bool has_msg; Held status; bool post_status; std::string path; };
    std::vector<Action> acts;
    uint64_t codegen;
    {
        std::lock_guard<std::mutex> lk(s.mu);
        codegen = s.codegen;
        if (!codegen) return;
        for (auto& [gc, call] : s.calls) {
            if (call.type == kUnary || !call.started) continue;
            npln::stream_poll(call.path, call.outbox);
            for (auto it = call.held.begin(); it != call.held.end();) {
                if (it->recv_dst && !call.outbox.empty()) {
                    acts.push_back({gc, it->tag, it->recv_dst, std::move(call.outbox.front()), true, *it, it->status != 0, call.path});
                    call.outbox.pop_front();
                    if (call.end_when_drained && call.outbox.empty()) call.ended = true;
                    it = call.held.erase(it);
                } else if (call.ended && (it->recv_dst || it->status)) {
                    acts.push_back({gc, it->tag, it->recv_dst, {}, false, *it, it->status != 0, call.path});
                    it = call.held.erase(it);
                } else {
                    ++it;
                }
            }
        }
    }
    for (Action& a : acts) {
        if (a.dst && ok(a.dst, 8)) {
            if (a.has_msg) npln::log_message("reply  ", a.path, a.msg);
            else npln::log_line("stream end %s", a.path.c_str());
            wr<uint64_t>(a.dst, a.has_msg ? make_byte_buffer(c, codegen, a.msg) : 0);
        }
        if (a.post_status) write_status(c, codegen, a.status, 0, {});
        post(c, codegen, a.call, a.tag);
    }
}

// ---- the two replaced functions --------------------------------------------------------------------------------------------------

void host_create(::Ctx* c) {
    State& s = st();
    const uint64_t sret = c->x[8], method = c->x[1];
    s.orig_create(c);
    if (!ok(sret, 0x30) || !ok(method, 0x10)) return;
    const uint64_t call = rd<uint64_t>(sret + kCallInCallObj);
    const std::string path = read_cstr(rd<uint64_t>(method));
    const uint32_t type = rd<uint32_t>(method + 8);
    if (!call || path.rfind("/nn.npln.", 0) != 0) {
        npln::log_line("CreateCall (passed to gRPC) %s type %u", path.c_str(), type);
        return;
    }
    {
        std::lock_guard<std::mutex> lk(s.mu);
        Call& cl = s.calls[call];
        cl = Call{};
        cl.path = path;
        cl.type = type;
    }
    npln::log_line("CreateCall %s type %u call %llx", path.c_str(), type, static_cast<unsigned long long>(call));
    NXLOG_I(kTag, "npln probe: serving %s", path.c_str());
}

void host_batch(::Ctx* c) {
    State& s = st();
    const uint64_t codegen = c->x[0], call = c->x[1], ops = c->x[2], nops = c->x[3], tag = c->x[4];
    std::string path;
    uint32_t type = 0;
    bool first_batch = false;
    {
        std::lock_guard<std::mutex> lk(s.mu);
        auto it = s.calls.find(call);
        if (it == s.calls.end()) path.clear();
        else {
            path = it->second.path;
            type = it->second.type;
            first_batch = !it->second.started;
            it->second.started = true;
            if (!s.codegen) {
                s.codegen = codegen;
                npln::log_line("CoreCodegen %llx: malloc %llx free %llx raw_buffer_create %llx slice_from_copied %llx",
                               static_cast<unsigned long long>(codegen), static_cast<unsigned long long>(codegen_fn(codegen, kSlotMalloc)),
                               static_cast<unsigned long long>(codegen_fn(codegen, kSlotFree)),
                               static_cast<unsigned long long>(codegen_fn(codegen, kSlotRawBufferCreate)),
                               static_cast<unsigned long long>(codegen_fn(codegen, kSlotSliceFromCopied)));
            }
        }
    }
    if (path.empty() || !ok(ops, nops * kOpSize) || nops > 16) {
        s.orig_batch(c);
        return;
    }

    std::string kinds;
    for (uint64_t i = 0; i < nops; ++i) kinds += std::to_string(rd<uint32_t>(ops + i * kOpSize)) + " ";
    npln::log_line("batch %s ops [%s] tag %llx", path.c_str(), kinds.c_str(), static_cast<unsigned long long>(tag));

    std::deque<std::string> out;
    if (first_batch && type != kUnary) npln::stream_open(path, out);
    bool client_closed = false, have_request = false, answered_in_full = false;
    npln::Reply reply;
    // pass 1: what the client sends
    for (uint64_t i = 0; i < nops; ++i) {
        const uint64_t op = ops + i * kOpSize;
        const uint32_t kind = rd<uint32_t>(op);
        if (kind == kOpSendMd && first_batch) log_metadata(rd<uint64_t>(op + kOpData + 8), rd<uint64_t>(op + kOpData));
        else if (kind == kOpSendClose) client_closed = true;
        else if (kind == kOpSendMsg) {
            std::string req;
            read_byte_buffer(rd<uint64_t>(op + kOpData), req);
            npln::log_message("request", path, req);
            if (type == kUnary) { reply = npln::unary(path, req); have_request = true; }
            else answered_in_full = npln::stream_write(path, req, out) || answered_in_full;
        }
    }
    Held h;
    h.tag = tag;
    bool hold = false;
    {
        std::lock_guard<std::mutex> lk(s.mu);
        Call& cl = s.calls[call];
        if (have_request) { cl.reply = reply; cl.replied = true; }
        if (first_batch && type == kServerStream && !out.empty()) cl.end_when_drained = true;
        for (std::string& m : out) cl.outbox.push_back(std::move(m));
        if (answered_in_full) {
            cl.end_when_drained = true;
            if (cl.outbox.empty()) cl.ended = true;
        }
        if (client_closed && type == kBidi) cl.ended = true;   // WritesDone on a bidi stream: finish it
        reply = cl.reply;
        // pass 2: what the client waits for
        for (uint64_t i = 0; i < nops; ++i) {
            const uint64_t op = ops + i * kOpSize, data = op + kOpData;
            const uint32_t kind = rd<uint32_t>(op);
            if (kind == kOpRecvMsg) { h.recv_dst = rd<uint64_t>(data); hold = hold || type != kUnary; }
            else if (kind == kOpRecvStatus) {
                h.trailing = rd<uint64_t>(data);
                h.status = rd<uint64_t>(data + 8);
                h.details = rd<uint64_t>(data + 0x10);
                h.errstr = rd<uint64_t>(data + 0x18);
                hold = hold || type != kUnary;
            }
        }
        if (hold) cl.held.push_back(h);
        if (type == kUnary && h.status) s.calls.erase(call);   // the status is the unary call's last batch
    }
    if (type == kUnary) {
        if (h.recv_dst && ok(h.recv_dst, 8)) {
            if (reply.status == 0) npln::log_message("reply  ", path, reply.message);
            else npln::log_line("reply   %s status %u %s", path.c_str(), reply.status, reply.details.c_str());
            wr<uint64_t>(h.recv_dst, reply.status == 0 ? make_byte_buffer(c, codegen, reply.message) : 0);
        }
        if (h.status) {
            write_status(c, codegen, h, reply.status, reply.details);
            write_trailing(c, codegen, h.trailing, reply.details_bin);
        }
    }
    if (!hold) {
        const ::Ctx saved = *c;
        post(c, codegen, call, tag);
        *c = saved;
    }
    flush(c);
    c->x[0] = 0;   // GRPC_CALL_OK
}

void install(const FeatureInstall& in) {
    State& s = st();
    const char* on = std::getenv("NXRT_PKP_NPLN_PROBE");
    if (s.installed || s.wanted || !on || std::strcmp(on, "1") != 0) return;
    const char* d = std::getenv("NXRT_PKP_NPLN_DIR");
    const std::string dir = d && *d ? d : "npln_capture";
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    npln::init(dir);
    s.create_addr = in.base + kCreateCall;
    s.batch_addr = in.base + kStartBatch;
    s.wanted = true;
    NXLOG_I(kTag, "npln probe: wanted, capture in %s (armed at the first game frame)", dir.c_str());
}

// At install the game's module has not registered its functions yet; the first game frame is early enough (no NPLN call before it).
void arm() {
    State& s = st();
    s.wanted = false;
    s.orig_create = fn_lookup(s.create_addr);
    s.orig_batch = fn_lookup(s.batch_addr);
    if (!s.orig_create || !s.orig_batch) {
        NXLOG_E(kTag, "npln probe: CreateCall / start_batch not found as lifted functions; probe off");
        return;
    }
    fn_register(s.create_addr, &host_create);
    fn_register(s.batch_addr, &host_batch);
    s.installed = true;
    NXLOG_I(kTag, "npln probe: on");
    npln::log_line("probe armed: CreateCall %llx, start_batch %llx", static_cast<unsigned long long>(s.create_addr),
                   static_cast<unsigned long long>(s.batch_addr));
}

void remove() {
    State& s = st();
    s.wanted = false;
    if (!s.installed) return;
    fn_register(s.create_addr, s.orig_create);
    fn_register(s.batch_addr, s.orig_batch);
    std::lock_guard<std::mutex> lk(s.mu);
    s.calls.clear();
    s.codegen = 0;
    s.installed = false;
}

void game_frame(::Ctx* c) {
    if (st().wanted) arm();
    if (st().installed) flush(c);
}

}  // namespace

const Feature kNplnProbeFeature = {.name = "npln_probe", .install = &install, .remove = &remove, .game_frame = &game_frame};

}  // namespace nxrt::games::pkp
