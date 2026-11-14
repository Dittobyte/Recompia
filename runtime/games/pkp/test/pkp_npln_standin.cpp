// SPDX-License-Identifier: GPL-3.0-or-later
// Test tool (local probe branch only): the NPLN stand-in's replies, document store and capture log. See pkp_npln_standin.h.
//
// Field numbers used below (NPLN protobuf, modding-docs/cloud-islands/NPLN-REFERENCE.md):
//   auth.v1   Token {1 user, 2 access_token, 3 refresh_token, 4 ttl Duration}; IssueTokenRequest {1 user, 2 external_id_token};
//             IssueAnonymousUserTokenRequest {1 tenant, ...}; IssuePrearrangedUserTokenResponse {1 User, 2 Token}; User {1 name, ... 5 short_id}
//   gamesync  Token {1 user_session, 2 access_token, 3 refresh_token, 4 ttl}; IssueTokenRequest {1 user_session, 2 matchmaking_id_token}
//             GetDocumentRequest {1 name, 2 read_mask, 3 transaction}; ReadDocumentsRequest {1 documents*}; ReadResult {1 found, 2 missing}
//             ListDocumentsRequest {1 parent, ...}; ListDocumentsResponse {1 documents*, 2 next_page_token}
//             Write/CommitTransactionRequest {1 write_operations*, 2 deferment_operations*, 3 transaction}; response {1 write_results*, 2 commit_time}
//             WriteOperation {1 update_document {1 Document, 2 update_mask {1 paths*}}, 2 merge_document {1 Document},
//                             3 transform_document {1 name, 2 field_transforms*}, 4 delete_document {1 name}}
//             WriteResult {1 update_result, 2 transform_result, 3 delete_result}; BeginTransactionResponse {1 transaction}
//             Document {1 name, 2 fields MapValue, 3 create_time, 4 update_time}; MapValue {1 map<string, Value>}
//             KeepUserSessionRequest {1 name, 2 echo | 3 update_target {1 Target} | 4 delete_target {1 name}}
//             KeepUserSessionResponse {1 echo | 2 document_change | 3 target_change}
//             Target {1 name, 2 documents {1 documents*} | 3 collection {1 collection}}
//             DocumentChange {1 target_id, 2 type (1 EXIST, 2 UPDATED, 3 DELETED), 3 document}; TargetChange {1 target_id, 2 type (1 UPDATED,
//             2 LISTED, 3 DELETED, 4 FAILED)}
#include "test/pkp_npln_standin.h"

#include <algorithm>
#include <chrono>
#include <cstdarg>
#include <cstdio>
#include <fstream>
#include <map>
#include <mutex>
#include <sstream>
#include <string_view>
#include <vector>

namespace nxrt::games::pkp::npln {
namespace {

// ---- protobuf wire helpers ---------------------------------------------------------------------------------------------------------

struct Pb {
    std::string b;
    Pb& varint(uint64_t v) {
        while (v >= 0x80) { b.push_back(static_cast<char>((v & 0x7f) | 0x80)); v >>= 7; }
        b.push_back(static_cast<char>(v));
        return *this;
    }
    Pb& key(uint32_t f, uint32_t wt) { return varint((uint64_t(f) << 3) | wt); }
    Pb& u(uint32_t f, uint64_t v) { return key(f, 0).varint(v); }
    Pb& bytes(uint32_t f, std::string_view s) { key(f, 2).varint(s.size()); b.append(s); return *this; }
    Pb& msg(uint32_t f, const Pb& m) { return bytes(f, m.b); }
};

struct Field {
    uint32_t num = 0, wt = 0;
    uint64_t v = 0;          // varint / fixed value
    std::string_view data;   // wire type 2
};

bool read_varint(std::string_view s, size_t& i, uint64_t& v) {
    v = 0;
    for (int sh = 0; sh < 64; sh += 7) {
        if (i >= s.size()) return false;
        const uint8_t c = static_cast<uint8_t>(s[i++]);
        v |= uint64_t(c & 0x7f) << sh;
        if (!(c & 0x80)) return true;
    }
    return false;
}

// All fields of one message, or false if the bytes are not a well-formed message.
bool parse(std::string_view s, std::vector<Field>& out) {
    out.clear();
    size_t i = 0;
    while (i < s.size()) {
        uint64_t k;
        if (!read_varint(s, i, k)) return false;
        Field f;
        f.num = static_cast<uint32_t>(k >> 3);
        f.wt = static_cast<uint32_t>(k & 7);
        if (f.num == 0) return false;
        switch (f.wt) {
        case 0: if (!read_varint(s, i, f.v)) return false; break;
        case 1: if (i + 8 > s.size()) return false; std::memcpy(&f.v, s.data() + i, 8); i += 8; break;
        case 5: if (i + 4 > s.size()) return false; { uint32_t x; std::memcpy(&x, s.data() + i, 4); f.v = x; } i += 4; break;
        case 2: {
            uint64_t n;
            if (!read_varint(s, i, n) || n > s.size() - i) return false;
            f.data = s.substr(i, static_cast<size_t>(n));
            i += static_cast<size_t>(n);
            break;
        }
        default: return false;
        }
        out.push_back(f);
    }
    return true;
}

std::string_view first(std::string_view s, uint32_t num) {
    std::vector<Field> fs;
    if (!parse(s, fs)) return {};
    for (const Field& f : fs) if (f.num == num && f.wt == 2) return f.data;
    return {};
}
bool has(std::string_view s, uint32_t num) {
    std::vector<Field> fs;
    if (!parse(s, fs)) return false;
    for (const Field& f : fs) if (f.num == num) return true;
    return false;
}
std::vector<std::string_view> all(std::string_view s, uint32_t num) {
    std::vector<std::string_view> r;
    std::vector<Field> fs;
    if (!parse(s, fs)) return r;
    for (const Field& f : fs) if (f.num == num && f.wt == 2) r.push_back(f.data);
    return r;
}

std::string hex(std::string_view s) {
    static const char* d = "0123456789abcdef";
    std::string r;
    r.reserve(s.size() * 2);
    for (unsigned char c : s) { r.push_back(d[c >> 4]); r.push_back(d[c & 15]); }
    return r;
}
std::string unhex(std::string_view s) {
    std::string r;
    int hi = -1;
    for (char c : s) {
        int v = (c >= '0' && c <= '9') ? c - '0' : (c >= 'a' && c <= 'f') ? c - 'a' + 10 : (c >= 'A' && c <= 'F') ? c - 'A' + 10 : -1;
        if (v < 0) continue;
        if (hi < 0) hi = v; else { r.push_back(static_cast<char>(hi << 4 | v)); hi = -1; }
    }
    return r;
}

bool printable(std::string_view s) {
    if (s.empty()) return false;
    for (unsigned char c : s) if (c < 0x20 || c > 0x7e) return false;
    return true;
}

// Generic field dump: nested messages are tried first, then text, then hex.
void dump(std::string_view s, int depth, std::string& out) {
    std::vector<Field> fs;
    const std::string pad(static_cast<size_t>(depth) * 2, ' ');
    if (depth > 12 || !parse(s, fs)) { out += pad + "<" + hex(s.substr(0, 256)) + ">\n"; return; }
    for (const Field& f : fs) {
        char head[64];
        std::snprintf(head, sizeof head, "%s%u", pad.c_str(), f.num);
        if (f.wt != 2) { out += head; out += f.wt == 0 ? ": " : f.wt == 1 ? ": fixed64 " : ": fixed32 "; out += std::to_string(f.v) + "\n"; continue; }
        std::vector<Field> sub;
        if (printable(f.data)) out += std::string(head) + ": \"" + std::string(f.data) + "\"\n";
        else if (!f.data.empty() && parse(f.data, sub)) { out += std::string(head) + " {\n"; dump(f.data, depth + 1, out); out += pad + "}\n"; }
        else out += std::string(head) + ": bytes(" + std::to_string(f.data.size()) + ") " + hex(f.data.substr(0, 256)) + "\n";
    }
}

// ---- state -------------------------------------------------------------------------------------------------------------------------

int64_t now_s() { return std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count(); }

Pb timestamp(int64_t s) { Pb t; t.u(1, static_cast<uint64_t>(s)); return t; }

struct Doc {
    std::map<std::string, std::string> fields;   // key -> serialized common.Value
    int64_t create = 0, update = 0;
};

struct WatchTarget {
    std::vector<std::string> docs;   // DocumentsTarget
    std::string collection;          // CollectionTarget
};

struct State {
    std::mutex mu;
    std::string dir;
    std::FILE* log = nullptr;
    std::map<std::string, Doc> store;
    std::map<std::string, WatchTarget> targets;     // target id -> what it watches
    std::deque<std::string> pushes;                 // KeepUserSession messages waiting for stream_poll
    std::map<std::string, bool> dirty;              // documents changed by the write in progress -> deleted
    uint64_t next_tx = 1;
    std::string tenant = "tenants/standin";         // "tenants/<id>" as the game last sent it: resource names are built under it
    std::map<std::string, std::string> globals;     // Gamesync named global values (load/store_global_value) -> serialized Value
    // The one game session this stand-in hosts (matchmaking), set by CreateGameSessionCreationTicket.
    struct Session {
        std::string ticket;        // "tenants/<t>/gameSessionCreationTickets/<id>"; empty = none created
        std::string id;            // game session id
        std::string password;      // GameSession.password as the create request sent it
        std::string properties;    // GameSession.properties (MapValue bytes) as sent
        std::string config;        // matchmaking config name as sent
        std::string user_def;      // the request's first UserDefinition, user replaced by our concrete name
        int64_t create = 0;
    } gs;
};
State& st() { static State s; return s; }

std::string read_file(const std::string& p, bool* ok = nullptr) {
    std::ifstream f(p, std::ios::binary);
    if (ok) *ok = static_cast<bool>(f);
    if (!f) return {};
    std::ostringstream ss;
    ss << f.rdbuf();
    return ss.str();
}

std::string short_name(const std::string& path) {   // "/nn.npln.gamesync.v1.Gamesync/GetDocument" -> "Gamesync.GetDocument"
    const size_t slash = path.rfind('/');
    if (slash == std::string::npos || slash == 0) return path;
    const size_t dot = path.rfind('.', slash);
    const std::string svc = path.substr(dot == std::string::npos ? 1 : dot + 1, slash - (dot == std::string::npos ? 1 : dot + 1));
    return svc + "." + path.substr(slash + 1);
}

void save_store_locked(State& s) {
    std::ofstream f(s.dir + "/store.txt", std::ios::binary | std::ios::trunc);
    for (const auto& [name, d] : s.store) {
        Pb m;
        for (const auto& [k, v] : d.fields) { Pb e; e.bytes(1, k).bytes(2, v); m.msg(1, e); }
        f << name << '\t' << hex(m.b) << '\t' << d.create << '\t' << d.update << '\n';
    }
}

void load_store_locked(State& s) {
    std::ifstream f(s.dir + "/store.txt", std::ios::binary);
    std::string line;
    while (std::getline(f, line)) {
        std::istringstream ls(line);
        std::string name, h;
        Doc d;
        if (!std::getline(ls, name, '\t') || !std::getline(ls, h, '\t')) continue;
        ls >> d.create >> d.update;
        for (std::string_view e : all(unhex(h), 1)) d.fields[std::string(first(e, 1))] = std::string(first(e, 2));
        s.store[name] = std::move(d);
    }
}

Pb encode_doc(const std::string& name, const Doc& d) {
    Pb m;
    for (const auto& [k, v] : d.fields) { Pb e; e.bytes(1, k).bytes(2, v); m.msg(1, e); }
    Pb doc;
    doc.bytes(1, name).msg(2, m).msg(3, timestamp(d.create)).msg(4, timestamp(d.update));
    return doc;
}

void read_doc_fields(std::string_view document, Doc& d, bool replace) {
    if (replace) d.fields.clear();
    for (std::string_view e : all(first(document, 2), 1)) d.fields[std::string(first(e, 1))] = std::string(first(e, 2));
}

// A field path of an update mask as the game sends it: the key in backticks (`ownerPlayerName`). Only top-level keys are handled.
std::string mask_key(std::string_view path) {
    if (path.size() >= 2 && path.front() == '`' && path.back() == '`') path = path.substr(1, path.size() - 2);
    return std::string(path);
}

// An 8-character document short alias from the game's alphabet (no vowels, no Z): the island's shortID.
std::string short_alias(uint64_t n) {
    static const char kAlphabet[] = "0123456789BCDFGHJKLMNPQRSTVWXY";
    std::string s = "STNDN";
    for (int i = 0; i < 3; ++i) { s.push_back(kAlphabet[n % 30]); n /= 30; }
    return s;
}

std::string last_segment(std::string_view name) {
    const size_t p = name.rfind('/');
    return std::string(p == std::string_view::npos ? name : name.substr(p + 1));
}

bool in_collection(const std::string& doc, const std::string& coll) {
    return doc.size() > coll.size() + 1 && doc.compare(0, coll.size(), coll) == 0 && doc[coll.size()] == '/' &&
           doc.find('/', coll.size() + 1) == std::string::npos;
}

// A document changed: remember it; flush_locked() sends one change per document after the whole write (a write that updates and then
// transforms the same document is one change, as on the open servers).
void notify_locked(State& s, const std::string& name, bool deleted) { s.dirty[name] = deleted; }

void push_change_locked(State& s, const std::string& name, bool deleted);
void flush_locked(State& s) {
    for (const auto& [name, deleted] : s.dirty) push_change_locked(s, name, deleted);
    s.dirty.clear();
}

// Queue a DocumentChange for every target that watches the document (KeepUserSession).
void push_change_locked(State& s, const std::string& name, bool deleted) {
    for (const auto& [tid, t] : s.targets) {
        bool hit = !t.collection.empty() && in_collection(name, t.collection);
        for (const std::string& n : t.docs) hit = hit || n == name;
        if (!hit) continue;
        Pb ch;
        ch.bytes(1, tid).u(2, deleted ? 3 : 2);
        if (!deleted) ch.msg(3, encode_doc(name, s.store[name]));
        Pb r;
        r.msg(2, ch);
        s.pushes.push_back(r.b);
    }
}

// common.Value builders and the integer reader.
Pb v_int(int64_t n) { Pb v; v.u(3, static_cast<uint64_t>(n)); return v; }
Pb v_str(std::string_view t) { Pb v; v.bytes(7, t); return v; }
Pb v_bytes(std::string_view t) { Pb v; v.bytes(8, t); return v; }
Pb v_map(std::string_view map_value) { Pb v; v.bytes(10, map_value); return v; }
int64_t int_of(std::string_view value) {
    std::vector<Field> fs;
    if (parse(value, fs)) for (const Field& f : fs) if (f.num == 3 && f.wt == 0) return static_cast<int64_t>(f.v);
    return 0;
}

// TransformDocument {1 name, 2 FieldTransform*}: FieldTransform {1 field_path, 2 set_server_value, 3 increment, 4 maximum, 5 minimum,
// 6 load_global_value, 7 store_global_value, 8 clear_global_value}. The transforms of one field run in order on a running value that
// starts as the document's field; load / store move it from / to a named global value (kept per stand-in, i.e. per game session).
// Pokopia assigns `upcsid` this way: load `__upcsidn`, bound 20000, increment 1, store `__upcsidn` (0x7101d41dc0); the results go back
// as TransformResult {1 Value*}, one per transform, which the client reads (0x7101d4a4f8). Only integer values are handled.
Pb transform_locked(State& s, std::string_view td) {
    const std::string name(first(td, 1));
    Doc& d = s.store[name];
    const int64_t t = now_s();
    if (!d.create) d.create = t;
    d.update = t;
    Pb results;
    std::vector<Field> fs;
    parse(td, fs);
    for (const Field& tf : fs) {
        if (tf.num != 2) continue;
        const std::string key = mask_key(first(tf.data, 1));
        int64_t cur = d.fields.count(key) ? int_of(d.fields[key]) : 0;
        std::vector<Field> ops;
        parse(tf.data, ops);
        for (const Field& o : ops) {
            switch (o.num) {
            case 2: cur = t; break;
            case 3: cur += int_of(o.data); break;
            case 4: cur = std::max(cur, int_of(o.data)); break;
            case 5: cur = std::min(cur, int_of(o.data)); break;
            case 6: { auto it = s.globals.find(std::string(o.data)); cur = it == s.globals.end() ? 0 : int_of(it->second); break; }
            case 7: s.globals[std::string(o.data)] = v_int(cur).b; break;
            case 8: s.globals.erase(std::string(o.data)); break;
            default: continue;
            }
        }
        d.fields[key] = v_int(cur).b;
        results.msg(1, v_int(cur));
        log_line("  store: transform %s `%s` = %lld", name.c_str(), key.c_str(), static_cast<long long>(cur));
    }
    notify_locked(s, name, false);
    return results;
}

// One WriteOperation; returns its WriteResult.
Pb apply_write_locked(State& s, std::string_view op) {
    Pb result, empty;
    const int64_t t = now_s();
    auto upsert = [&](std::string_view document, bool replace, std::string_view mask) {
        const std::string name(first(document, 1));
        Doc& d = s.store[name];
        if (!d.create) d.create = t;
        d.update = t;
        const std::vector<std::string_view> paths = all(mask, 1);
        if (!paths.empty() && !(paths.size() == 1 && paths[0] == "*")) {   // update_mask: only the listed top-level keys; "*" = all
            Doc in;
            read_doc_fields(document, in, true);
            for (std::string_view p : all(mask, 1)) {
                const std::string k = mask_key(p);
                auto it = in.fields.find(k);
                if (it == in.fields.end()) d.fields.erase(k); else d.fields[k] = it->second;
            }
        } else {
            read_doc_fields(document, d, replace);
        }
        log_line("  store: %s %s (%zu fields)", replace ? "update" : "merge", name.c_str(), d.fields.size());
        notify_locked(s, name, false);
    };
    std::vector<Field> fs;
    parse(op, fs);
    for (const Field& f : fs) {
        if (f.num == 1) { upsert(first(f.data, 1), true, first(f.data, 2)); result.msg(1, empty); }
        else if (f.num == 2) { upsert(first(f.data, 1), false, {}); result.msg(1, empty); }
        else if (f.num == 3) {
            result.msg(2, transform_locked(s, f.data));
        } else if (f.num == 4) {
            const std::string name(first(f.data, 1));
            s.store.erase(name);
            log_line("  store: delete %s", name.c_str());
            notify_locked(s, name, true);
            result.msg(3, empty);
        }
    }
    return result;
}

// Ugcstore CommitDocuments {1 tenant, 2 write_operations*}: WriteOperation {1 update_document {1 Document, 2 update_mask}, 2 delete_document
// {1 name}, 6 transform_document, 3 set_attachment {1 parent, 2 body, 4 mime_type}, 4 unset_attachment {1 parent}, 5 import_attachment
// {1 parent, 2 uri}}; WriteResult {1 update_time, 2 transform_results*}. Attachments are kept as the document "<parent>@attachment" with
// one bytes value "body", so a later run can see what the game uploaded.
Pb ugc_commit_locked(State& s, std::string_view request) {
    Pb resp;
    const int64_t t = now_s();
    for (std::string_view op : all(request, 2)) {
        std::vector<Field> fs;
        parse(op, fs);
        for (const Field& f : fs) {
            if (f.num == 1) {
                const std::string_view document = first(f.data, 1), mask = first(f.data, 2);
                const std::string name(first(document, 1));
                Doc& d = s.store[name];
                if (!d.create) d.create = t;
                d.update = t;
                const std::vector<std::string_view> paths = all(mask, 1);
                if (!paths.empty() && !(paths.size() == 1 && paths[0] == "*")) {
                    Doc in;
                    read_doc_fields(document, in, true);
                    for (std::string_view path : paths) {
                        const std::string k = mask_key(path);
                        auto it = in.fields.find(k);
                        if (it == in.fields.end()) d.fields.erase(k); else d.fields[k] = it->second;
                    }
                } else {
                    read_doc_fields(document, d, true);
                }
                log_line("  ugcstore: update %s (%zu fields)", name.c_str(), d.fields.size());
            } else if (f.num == 2) {
                const std::string name(first(f.data, 1));
                s.store.erase(name);
                log_line("  ugcstore: delete %s", name.c_str());
            } else if (f.num == 3) {
                const std::string name = std::string(first(f.data, 1)) + "@attachment";
                Doc& d = s.store[name];
                if (!d.create) d.create = t;
                d.update = t;
                Pb v;
                v.bytes(8, first(f.data, 2));   // common.Value bytes_value
                d.fields["body"] = v.b;
                log_line("  ugcstore: attachment %s, %zu bytes, mime '%s'", name.c_str(), first(f.data, 2).size(),
                         std::string(first(f.data, 4)).c_str());
            } else if (f.num == 4) {
                s.store.erase(std::string(first(f.data, 1)) + "@attachment");
            } else {
                log_line("  ugcstore: write operation %u not applied", f.num);
            }
            Pb wr;
            wr.msg(1, timestamp(t));
            resp.msg(1, wr);
        }
    }
    resp.msg(2, timestamp(t));
    save_store_locked(s);
    return resp;
}

Pb write_ops_locked(State& s, std::string_view request) {
    Pb resp;
    for (std::string_view op : all(request, 1)) resp.msg(1, apply_write_locked(s, op));
    if (has(request, 2)) log_line("  deferment operations present (not applied)");
    resp.msg(2, timestamp(now_s()));
    flush_locked(s);
    save_store_locked(s);
    return resp;
}

// Tokens are JWT-shaped but unsigned ({"alg":"none"} header): the open servers issue ES256 JWTs and no JWT parsing was found in the game's
// NPLN code, so the shape is kept in case something splits on the dots.
std::string fake_jwt(std::string_view tag) {
    return std::string("eyJhbGciOiJub25lIiwidHlwIjoiSldUIn0.") + "c3RhbmRpbg" + std::string(tag) + ".c2ln";
}

// The game parses resource names: a user is "tenants/<tenant>/users/<id>" (0x710133e1c0 aborts on anything else).
// The id itself must be "u-" + lower-case base32 (a-z2-7), under 29 characters: the game decodes it to its 17-byte user id (0x7101633460)
// and raises KTGL_ONLINE_E_APPLICATION_FAILED_TO_GET_NPLN_USER_ID (application error 9024) when it does not parse. Real ids have 26.
std::string user_name(const State& s) { return s.tenant + "/users/u-standinaaaaaaaaaaaaaaaaaaa"; }

// "tenants/<id>" out of a resource name that starts with it, kept for the names this stand-in makes.
void note_tenant(State& s, std::string_view name) {
    if (name.rfind("tenants/", 0) != 0) return;
    const size_t end = name.find('/', 8);
    s.tenant = std::string(name.substr(0, end));
}

Pb auth_token(const State& s, std::string_view user) {
    Pb ttl, tok;
    ttl.u(1, 3600);
    const std::string own = user_name(s);
    tok.bytes(1, user.empty() ? std::string_view(own) : user).bytes(2, fake_jwt("auth")).bytes(3, fake_jwt("authrefresh")).msg(4, ttl);
    return tok;
}

// ---- matchmaking (GameSessionService) ----------------------------------------------------------------------------------------------
// Shapes and the client's reads: modding-docs/cloud-islands/GAMESYNC-RE.md section 11 (K numbers, P reads).
//   GameSessionCreationTicket {1 name, 2 matchmaking_config, 3 user_definitions*, 4 state (1 PENDING, 2 SUCCEEDED, 5 FAILED),
//                              5 matched_user_sessions*, 6 game_session}
//   GameSession {1 name, 2 max_participant_count, 3 current_participant_count, 4 can_participate, 5 is_public, 6 password, 7 state,
//                8 host, 9 port, 10 create_time, 11 properties, 12 user_sessions*}
//   MatchedUserSession {1 user_definition, 2 user_session, 3 matchmaking_id_token}; UserDefinition {1 user, 2 attributes, 3 latency_data}
//   UserSession {1 name, 2 user, 3 latency_data, 4 create_time, 5 state (2 ACTIVE), 6 team, 7 attributes}
// Every name must parse (the ticket name aborts the SDK when empty, 0x7101c2a390). GameSession.host:port is where the client opens its
// Gamesync channel; in-process the channel never connects, but an empty host fails at once (2321-4608 on other titles).
constexpr const char* kUserSessionId = "standin-us-1";
constexpr const char* kGamesyncHost = "gamesync.standin";
constexpr int kMaxParticipants = 4;   // a guess: the real value comes from the matchmaking config on Nintendo's side

std::string gs_name(const State& s) { return s.tenant + "/gameSessions/" + s.gs.id; }
std::string us_name(const State& s) { return gs_name(s) + "/userSessions/" + kUserSessionId; }

Pb game_session_locked(const State& s) {
    Pb g;
    g.bytes(1, gs_name(s)).u(2, kMaxParticipants).u(3, 1).u(4, 1).u(5, 1).bytes(6, s.gs.password).u(7, 2).bytes(8, kGamesyncHost)
        .u(9, 443).msg(10, timestamp(s.gs.create)).bytes(11, s.gs.properties);
    return g;
}

Pb user_session_locked(const State& s) {
    Pb u;
    u.bytes(1, us_name(s)).bytes(2, user_name(s)).msg(4, timestamp(s.gs.create)).u(5, 2);
    return u;
}

Pb matched_locked(const State& s) {
    Pb m;
    m.bytes(1, s.gs.user_def).bytes(2, us_name(s)).bytes(3, fake_jwt("mm"));
    return m;
}

Pb ticket_locked(const State& s, uint64_t state) {
    Pb t;
    t.bytes(1, s.gs.ticket).bytes(2, s.gs.config).bytes(3, s.gs.user_def).u(4, state);
    if (state == 2) t.msg(5, matched_locked(s)).msg(6, game_session_locked(s));
    return t;
}

// CreateGameSessionCreationTicket {1 parent, 2 GameSessionCreationTicket, 5 "<alias code><4 chars>" (not in kinnay's schema; used as
// the game session id here)}. The session is created at once; Track reports it as SUCCEEDED.
Pb create_ticket_locked(State& s, std::string_view req) {
    const std::string_view t = first(req, 2), g = first(t, 6);
    State::Session& gs = s.gs;
    const std::string want(first(req, 5));
    gs.id = want.empty() || want.find('/') != std::string::npos ? "standin-gs-" + std::to_string(s.next_tx++) : want;
    gs.ticket = s.tenant + "/gameSessionCreationTickets/standin-ticket-" + std::to_string(s.next_tx++);
    gs.password = std::string(first(g, 6));
    gs.properties = std::string(first(g, 11));
    gs.config = std::string(first(t, 2));
    gs.create = now_s();
    Pb ud;   // the first user definition with the concrete user name ("users/current" bounces on other titles' clients)
    std::vector<Field> fs;
    parse(first(t, 3), fs);
    ud.bytes(1, user_name(s));
    for (const Field& f : fs) if (f.num != 1 && f.wt == 2) ud.bytes(f.num, f.data);
    gs.user_def = ud.b;
    log_line("  matchmaking: game session %s, ticket %s", gs_name(s).c_str(), gs.ticket.c_str());
    return ticket_locked(s, 1);
}

// AllocateIceServerSet {1 tenant, 2 user}: a complete set (other titles reject a set with any part missing and never get a station).
// The servers point at the loopback address: nothing answers there yet, and the capture shows whether the host probes them.
Pb ice_servers_locked(const State& s) {
    Pb stun, turn, ttl, cache, set;
    stun.bytes(1, "127.0.0.1").u(2, 3478).u(3, 1);
    turn.bytes(1, "127.0.0.1").u(2, 3478).u(3, 1).bytes(4, std::to_string(now_s() + 86400) + ":" + user_name(s))
        .bytes(5, "c3RhbmRpbnR1cm4=");
    cache.u(1, 90);
    set.bytes(1, s.tenant + "/iceServerSets/standin-ice-1").msg(2, stun).msg(3, turn).msg(4, ttl).msg(5, timestamp(now_s()))
        .msg(6, cache);
    return set;
}

// ---- Gamesync session documents ----------------------------------------------------------------------------------------------------
// After IssueToken the client watches its own user-session document docs/__us/<uss> and waits for it ("Timed out to get my
// UserSession."); the server makes it. Readers: __us keys at 0x7101d4c2bc.., __stg reader 0x7101d4bfec (gsid, addr, p, mcn, maxu, rs;
// rs is read as bytes). Values for a lone host follow the open servers (GAMESYNC-RE.md 11.6).
void put_doc_locked(State& s, const std::string& name, std::initializer_list<std::pair<const char*, Pb>> fields) {
    Doc& d = s.store[name];
    d.create = d.update = now_s();
    for (const auto& [k, v] : fields) d.fields[k] = v.b;
}

std::string uss_of(std::string_view user_session) { return user_session.empty() ? kUserSessionId : last_segment(user_session); }

void make_user_session_doc_locked(State& s, const std::string& uss) {
    const std::string name = "docs/__us/" + uss;
    if (s.store.count(name)) return;
    put_doc_locked(s, name, {{"uid", v_str(last_segment(user_name(s)))}, {"ussid", v_int(1)}, {"ucsid", v_int(1)}, {"upcsid", v_int(1)},
                             {"pgn", v_str("All")}, {"st", v_int(2)}, {"tn", v_str("")}, {"att", v_map("")}, {"ltc", v_map("")}});
    log_line("  session: made %s", name.c_str());
}

// A watched document that does not exist yet and that the server owns: the session data under __stg. Others stay missing (logged).
bool synthesize_locked(State& s, const std::string& name) {
    if (name.find("__stg") == std::string::npos) return false;
    put_doc_locked(s, name, {{"gsid", v_str(s.gs.id)}, {"addr", v_str(kGamesyncHost)}, {"p", v_int(443)},
                             {"mcn", v_str(last_segment(s.gs.config))}, {"maxu", v_int(kMaxParticipants)},
                             {"rs", v_bytes(std::string(32, '\0'))}});
    log_line("  session: made %s", name.c_str());
    return true;
}

// Built-in replies by "Service.Method".
Reply builtin_locked(State& s, const std::string& name, const std::string& req) {
    Reply r;
    Pb m;
    note_tenant(s, first(req, 1));   // field 1 of every request is a resource name (tenant, user, parent, document ...)
    if (name == "Auth.IssueToken" || name == "Auth.RefreshToken") {
        m.msg(1, auth_token(s, first(req, 1)));
    } else if (name == "Auth.IssueAnonymousUserToken" || name == "Auth.RefreshAnonymousUserToken") {
        m.msg(1, auth_token(s, {}));
    } else if (name == "Auth.IssuePrearrangedUserToken") {
        Pb user;
        user.bytes(1, user_name(s)).u(5, 1);
        m.msg(1, user).msg(2, auth_token(s, {}));
    } else if (name == "Auth.CreateUser") {
        m.bytes(1, user_name(s)).u(5, 1);
    } else if (name == "Gamesync.IssueToken" || name == "Gamesync.RefreshToken") {
        Pb ttl, tok;
        const std::string_view uss = first(req, 1);
        ttl.u(1, 28800);   // the open servers' Gamesync token lifetime (8 h)
        const std::string own = s.tenant + "/userSessions/standin0000000001";
        tok.bytes(1, uss.empty() ? std::string_view(own) : uss).bytes(2, fake_jwt("gs"))
            .bytes(3, fake_jwt("gsrefresh")).msg(4, ttl);
        m.msg(1, tok);
        make_user_session_doc_locked(s, uss_of(uss));
        save_store_locked(s);
    } else if (name == "GameSessionService.CreateGameSessionCreationTicket") {
        m = create_ticket_locked(s, req);
    } else if (name == "GameSessionService.GetGameSession") {
        if (s.gs.ticket.empty()) { r.status = 5; r.details = "NotFound. reason: game session not found"; return r; }
        m = game_session_locked(s);
        m.msg(12, user_session_locked(s));
    } else if (name == "GameSessionService.IssueMatchmakingIdToken") {   // {1 matched_user_sessions*, 2 game_session}
        if (!s.gs.ticket.empty()) m.msg(1, matched_locked(s)).msg(2, game_session_locked(s));
    } else if (name == "GameSessionService.ListUserSessions") {           // {1 user_sessions*}
        if (!s.gs.ticket.empty()) m.msg(1, user_session_locked(s));
    } else if (name == "GameSessionService.GetUserSession") {
        if (s.gs.ticket.empty()) { r.status = 5; r.details = "NotFound. reason: user session not found"; return r; }
        m = user_session_locked(s);
    } else if (name == "GameSessionService.AllocateIceServerSet") {
        m = ice_servers_locked(s);
    } else if (name == "Gamesync.GetDocument") {
        const std::string doc(first(req, 1));
        auto it = s.store.find(doc);
        if (it == s.store.end()) { r.status = 5; r.details = "document not found"; return r; }
        m = encode_doc(doc, it->second);
    } else if (name == "Gamesync.ReadDocuments") {
        for (std::string_view d : all(req, 1)) {
            Pb rr;
            auto it = s.store.find(std::string(d));
            if (it == s.store.end()) rr.bytes(2, d); else rr.msg(1, encode_doc(it->first, it->second));
            m.msg(1, rr);
        }
        m.msg(2, timestamp(now_s()));
    } else if (name == "Gamesync.ListDocuments") {
        const std::string parent(first(req, 1));
        for (const auto& [n, d] : s.store) if (in_collection(n, parent)) m.msg(1, encode_doc(n, d));
    } else if (name == "Gamesync.WriteDocuments" || name == "Gamesync.CommitTransaction") {
        m = write_ops_locked(s, req);
    } else if (name == "Gamesync.LazyWriteDocuments") {
        for (std::string_view op : all(req, 1)) {   // LazyWriteOperation {1 merge, 2 transform}: same shapes as WriteOperation 2 / 3
            Pb as;
            std::vector<Field> fs;
            parse(op, fs);
            for (const Field& f : fs) as.bytes(f.num + 1, f.data);
            apply_write_locked(s, as.b);
        }
        flush_locked(s);
        save_store_locked(s);
        m.msg(1, timestamp(now_s()));
    } else if (name == "Ugcstore.GetDocument") {
        const std::string doc(first(req, 1));
        auto it = s.store.find(doc);
        if (it == s.store.end()) {
            r.status = 5;
            r.details = "NotFound. reason: \"Document:\"" + doc + "\" Not Found\"";
            return r;
        }
        m = encode_doc(doc, it->second);
    } else if (name == "Ugcstore.CommitDocuments") {
        m = ugc_commit_locked(s, req);
    } else if (name == "Ugcstore.CreateDocumentShortAlias") {   // {1 parent, 2 DocumentShortAlias {1 name, 2 document, 3 scope}}
        const std::string_view alias = first(req, 2);
        std::string an(first(alias, 1));
        // The game parses the name as tenants/<t>/scopes/<scope>/documentShortAliases/<code> (0x71016ce560) and aborts otherwise.
        if (an.empty())
            an = std::string(first(req, 1)) + "/scopes/" + std::string(first(alias, 3)) + "/documentShortAliases/" + short_alias(s.next_tx++);
        Doc& d = s.store["@alias/" + an];
        d.create = d.update = now_s();
        Pb doc, scope;
        doc.bytes(7, first(alias, 2));
        scope.bytes(7, first(alias, 3));
        d.fields["document"] = doc.b;
        d.fields["scope"] = scope.b;
        save_store_locked(s);
        m.bytes(1, an).bytes(2, first(alias, 2)).bytes(3, first(alias, 3));
    } else if (name == "Ugcstore.GetDocumentShortAlias") {
        auto it = s.store.find("@alias/" + std::string(first(req, 1)));
        if (it == s.store.end()) { r.status = 5; r.details = "NotFound. reason: alias not found"; return r; }
        m.bytes(1, first(req, 1)).bytes(2, first(it->second.fields["document"], 7)).bytes(3, first(it->second.fields["scope"], 7));
    } else if (name == "Ugcstore.BulkGetDocumentShortAliases") {
        for (std::string_view q : all(req, 1)) {
            Pb res;
            auto it = s.store.find("@alias/" + std::string(first(q, 1)));
            if (it == s.store.end()) res.bytes(2, first(q, 1));
            else {
                Pb a;
                a.bytes(1, first(q, 1)).bytes(2, first(it->second.fields["document"], 7)).bytes(3, first(it->second.fields["scope"], 7));
                res.msg(1, a);
            }
            m.msg(1, res);
        }
    } else if (name == "Ugcstore.IssueUploadUri" || name == "Ugcstore.IssueAttachmentUri") {
        m.bytes(1, "https://standin.invalid/ugc/" + std::to_string(s.next_tx++));
    } else if (name == "Gamesync.BeginTransaction") {
        m.bytes(1, "standin-tx-" + std::to_string(s.next_tx++));
    }
    // everything else: OK with an empty message (all defaults), which the capture log shows
    r.message = std::move(m.b);
    return r;
}

}  // namespace

void init(const std::string& dir) {
    State& s = st();
    std::lock_guard<std::mutex> lk(s.mu);
    if (s.log) return;
    s.dir = dir;
    s.log = std::fopen((dir + "/capture.log").c_str(), "ab");
    load_store_locked(s);
    if (s.log) std::fprintf(s.log, "==== npln stand-in started, %zu stored documents\n", s.store.size()), std::fflush(s.log);
}

void log_line(const char* fmt, ...) {
    State& s = st();
    if (!s.log) return;
    char buf[2048];
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
    std::fprintf(s.log, "[%lld.%03lld] %s\n", static_cast<long long>(ms / 1000), static_cast<long long>(ms % 1000), buf);
    std::fflush(s.log);
}

void log_message(const char* what, const std::string& path, const std::string& bytes) {
    State& s = st();
    if (!s.log) return;
    std::string tree;
    dump(bytes, 1, tree);
    log_line("%s %s (%zu bytes) %s", what, path.c_str(), bytes.size(), hex(bytes).c_str());
    std::fputs(tree.c_str(), s.log);
    std::fflush(s.log);
}

// What NPLN's services attach to an error (seen by the open servers on a console capture; a bare NOT_FOUND made a client retry without
// end): trailing metadata grpc-status-details-bin = google.rpc.Status {1 code, 2 message, 3 details: Any {1 type_url, 2 value}} with an
// nn.npln.errdetails.NError {1 trace_id (32 hex), <code's detail field> = 0 (GENERIC), 19 a 16-hex id}. The NError detail field number is
// the grpc status code + 1 (CANCELLED 1 -> field 2 ... UNAUTHENTICATED 16 -> field 17).
std::string status_details(uint32_t code, const std::string& message) {
    Pb ne, any, st;
    ne.bytes(1, "5374616e64696e000000000000000001");
    if (code >= 1 && code <= 16) ne.u(code + 1, 0);
    ne.bytes(19, "5374616e64696e01");
    any.bytes(1, "type.googleapis.com/nn.npln.errdetails.NError").bytes(2, ne.b);
    st.u(1, code).bytes(2, message).msg(3, any);
    return st.b;
}

Reply unary(const std::string& path, const std::string& request) {
    State& s = st();
    const std::string name = short_name(path);
    bool have_hex = false, have_status = false;
    const std::string over = read_file(s.dir + "/" + name + ".hex", &have_hex);
    const std::string code = read_file(s.dir + "/" + name + ".status", &have_status);
    Reply r;
    if (have_hex || have_status) {
        r.message = unhex(over);
        r.status = have_status ? static_cast<uint32_t>(std::strtoul(code.c_str(), nullptr, 10)) : 0;
        log_line("reply from override files for %s (status %u)", name.c_str(), r.status);
    } else {
        std::lock_guard<std::mutex> lk(s.mu);
        r = builtin_locked(s, name, request);
    }
    if (r.status != 0) r.details_bin = status_details(r.status, r.details);
    return r;
}

void stream_open(const std::string& path, std::deque<std::string>& out) {
    State& s = st();
    const std::string name = short_name(path);
    for (int n = 1;; ++n) {
        bool ok = false;
        const std::string h = read_file(s.dir + "/" + name + "." + std::to_string(n) + ".hex", &ok);
        if (!ok) break;
        out.push_back(unhex(h));
    }
}

bool stream_write(const std::string& path, const std::string& request, std::deque<std::string>& out) {
    const std::string name = short_name(path);
    State& s = st();
    std::lock_guard<std::mutex> lk(s.mu);
    if (name == "Ugcstore.BulkGetDocuments") {   // {1 parent, 2 names*}: one {1 found | 2 missing, 4 read_time} per name, then the end
        for (std::string_view n : all(request, 2)) {
            Pb r;
            auto it = s.store.find(std::string(n));
            if (it == s.store.end()) r.bytes(2, n); else r.msg(1, encode_doc(it->first, it->second));
            r.msg(4, timestamp(now_s()));
            out.push_back(r.b);
        }
        return true;
    }
    if (name == "Ugcstore.RunQuery") {           // no query engine: no results, and the capture shows the query
        log_line("  ugcstore: RunQuery answered with no results");
        return true;
    }
    if (name == "GameSessionService.TrackGameSessionCreationTicket") {   // {1 ticket name}: the final ticket, then the end (status OK)
        // The client reads the stream to its end and then acts on the last ticket (0x7101bf3f80): 2 SUCCEEDED, else an error.
        Pb t;
        if (s.gs.ticket.empty()) t.bytes(1, first(request, 1)).u(4, 5);
        else t = ticket_locked(s, 2);
        out.push_back(t.b);
        return true;
    }
    if (name != "Gamesync.KeepUserSession") return false;
    std::vector<Field> fs;
    parse(request, fs);
    for (const Field& f : fs) {
        if (f.num == 2) {   // echo: the heartbeat, answered with the same text
            Pb r;
            r.bytes(1, f.data);
            out.push_back(r.b);
        } else if (f.num == 3) {   // update_target: UPDATED, one EXIST per existing document, LISTED
            const std::string_view target = first(f.data, 1);
            const std::string tid = last_segment(first(target, 1));
            WatchTarget w;
            for (std::string_view d : all(first(target, 2), 1)) w.docs.emplace_back(d);
            w.collection = std::string(first(first(target, 3), 1));
            auto change = [&](uint64_t type) { Pb c, r; c.bytes(1, tid).u(2, type); r.msg(3, c); out.push_back(r.b); };
            change(1);
            std::vector<std::string> names = w.docs;
            if (!w.collection.empty()) for (const auto& [n, d] : s.store) if (in_collection(n, w.collection)) names.push_back(n);
            for (const std::string& n : names) {
                auto it = s.store.find(n);
                if (it == s.store.end() && synthesize_locked(s, n)) it = s.store.find(n);
                if (it == s.store.end()) { log_line("  session: %s watched but missing", n.c_str()); continue; }
                Pb c, r;
                c.bytes(1, tid).u(2, 1).msg(3, encode_doc(n, it->second));
                r.msg(2, c);
                out.push_back(r.b);
            }
            change(2);
            s.targets[tid] = std::move(w);
            log_line("  session: target %s watches %zu documents, collection '%s'", tid.c_str(), s.targets[tid].docs.size(),
                     s.targets[tid].collection.c_str());
        } else if (f.num == 4) {   // delete_target
            const std::string tid = last_segment(first(f.data, 1));
            s.targets.erase(tid);
            Pb c, r;
            c.bytes(1, tid).u(2, 3);
            r.msg(3, c);
            out.push_back(r.b);
        }
    }
    return false;
}

void stream_poll(const std::string& path, std::deque<std::string>& out) {
    if (short_name(path) != "Gamesync.KeepUserSession") return;
    State& s = st();
    std::lock_guard<std::mutex> lk(s.mu);
    while (!s.pushes.empty()) { out.push_back(std::move(s.pushes.front())); s.pushes.pop_front(); }
}

}  // namespace nxrt::games::pkp::npln
