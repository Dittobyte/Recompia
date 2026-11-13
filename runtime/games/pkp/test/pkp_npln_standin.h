// SPDX-License-Identifier: GPL-3.0-or-later
// Test tool (local probe branch only, never shipped): the in-process NPLN stand-in behind pkp_npln_probe.cpp. Host-side only: it never
// touches guest memory. It answers NPLN gRPC methods by path with protobuf bytes, keeps a small document store for Gamesync, and logs
// every request and reply (hex plus a generic protobuf field dump) to <dir>/capture.log.
//
// Message numbers follow the NPLN protobuf definitions (auth.v1, gamesync.v1, common.v1) as reconstructed in
// modding-docs/cloud-islands (NPLN-REFERENCE.md); server behaviour (echo heartbeats, target UPDATED -> EXIST* -> LISTED) follows the
// open NPLN servers studied there.
//
// Overrides, read from <dir> each time a call needs them (so a run can be steered without a rebuild):
//   <Service>.<Method>.hex      unary reply bytes (hex, whitespace ignored), e.g. Gamesync.GetDocument.hex
//   <Service>.<Method>.status   unary reply status code (decimal; nonzero sends no message)
//   <Service>.<Method>.<n>.hex  stream replies, n = 1, 2, ... queued when the stream starts
// <dir> also holds store.txt, the Gamesync document store (one "name<TAB>hex(MapValue)" per line), kept across runs.
#pragma once
#include <cstdint>
#include <deque>
#include <string>

namespace nxrt::games::pkp::npln {

struct Reply {
    uint32_t status = 0;      // grpc status code; nonzero: no message is sent
    std::string message;      // serialized protobuf (may be empty = all defaults)
    std::string details;      // status details text
    std::string details_bin;  // trailing metadata grpc-status-details-bin: a google.rpc.Status with an NError (filled by unary())
};

void init(const std::string& dir);                  // opens the capture log, loads the store
void log_line(const char* fmt, ...);                // one line into capture.log
void log_message(const char* what, const std::string& path, const std::string& bytes);   // hex + field dump

// A unary call: the request bytes in, the reply out.
Reply unary(const std::string& path, const std::string& request);

// A stream call. open() runs once, at the first batch of the call; write() once per client message. Both append the server messages to
// send, in order, to `out`. write() returns true when the stream ends after those messages (a server stream answered in full).
void stream_open(const std::string& path, std::deque<std::string>& out);
bool stream_write(const std::string& path, const std::string& request, std::deque<std::string>& out);
// Server-initiated messages since the last poll (KeepUserSession: document changes after a write to a watched document).
void stream_poll(const std::string& path, std::deque<std::string>& out);

}  // namespace nxrt::games::pkp::npln
