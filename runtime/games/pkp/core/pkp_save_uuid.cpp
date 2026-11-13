// SPDX-License-Identifier: GPL-3.0-or-later
// Pokémon Pokopia: repair of the shared player UUID (pkp_save_uuid.h). CMNDAT layout from berichan/PokoHex (GPL-3.0, SaveFile.cs):
// magic 0x31227687, end of the compressed data at +0x10, zlib stream from 0x130. The rewrite is the one work/tools/pkp_uuid.py made
// (checked in game: a save so changed joins a host made from the same original save).
#include "core/pkp_save_uuid.h"
#include "core/pkp_save_files.h"
#include "core/pkp_settings.h"

#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "miniz.h"
#include "nxrt/log.h"
#include "nxrt/entropy.h"

namespace nxrt::games::pkp {
namespace {

namespace stdfs = std::filesystem;
constexpr const char* kTag = "pkp";

// The UUID every save made before the RandomEntropy fix has (in memory order, as the save stores it).
constexpr uint8_t kShared[16] = {0xb9, 0xae, 0x85, 0xed, 0x20, 0xe7, 0x4f, 0x6b, 0x89, 0xa1, 0x9f, 0x30, 0xfc, 0xf9, 0xf0, 0xf9};
constexpr uint32_t kCmnMagic = 0x31227687;
constexpr size_t kCmnHeader = 0x130;
constexpr size_t kCmnEndAt = 0x10;
constexpr size_t kSysUuidAt = 0x61;   // SYDAT: the plain copy of the player UUID (the same offset in every 2.0.1 save seen)

using Bytes = std::vector<uint8_t>;

using save_files::u8;

bool read_all(const stdfs::path& p, Bytes* out) {
    std::ifstream f(p, std::ios::binary);
    if (!f) return false;
    out->assign(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
    return f.good() || f.eof();
}

// Writes next to the file, then replaces it with one rename.
bool write_replace(const stdfs::path& p, const Bytes& b) {
    const stdfs::path tmp(p.wstring() + L".uuidtmp");
    {
        std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
        if (!f) return false;
        f.write(reinterpret_cast<const char*>(b.data()), static_cast<std::streamsize>(b.size()));
        f.flush();
        if (!f) return false;
    }
    if (MoveFileExW(tmp.c_str(), p.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) return true;
    std::error_code ec;
    stdfs::remove(tmp, ec);
    return false;
}

size_t replace_all(Bytes& b, const uint8_t* from, const uint8_t* to) {
    size_t n = 0;
    if (b.size() < 16) return 0;
    for (size_t i = 0; i + 16 <= b.size();) {
        if (std::memcmp(b.data() + i, from, 16) == 0) {
            std::memcpy(b.data() + i, to, 16);
            ++n;
            i += 16;
        } else {
            ++i;
        }
    }
    return n;
}

uint32_t rd32(const Bytes& b, size_t at) {
    uint32_t v;
    std::memcpy(&v, b.data() + at, 4);
    return v;
}

// A file with the UUID `from` replaced by `to`: *count places, *out the new contents. False when it cannot be read or is not the expected
// layout.
bool rewrite(const stdfs::path& p, bool cmndat, const uint8_t* from, const uint8_t* to, size_t* count, Bytes* out, std::string* why) {
    Bytes file;
    if (!read_all(p, &file)) { *why = "cannot be read"; return false; }
    if (!cmndat) {
        *out = file;
        *count = replace_all(*out, from, to);
        return true;
    }
    if (file.size() < kCmnHeader || rd32(file, 0) != kCmnMagic) { *why = "not a Pokopia common save"; return false; }
    const uint32_t end = rd32(file, kCmnEndAt);
    if (end <= kCmnHeader || end > file.size()) { *why = "bad compressed size"; return false; }
    size_t raw_n = 0;
    void* raw_p = tinfl_decompress_mem_to_heap(file.data() + kCmnHeader, end - kCmnHeader, &raw_n, TINFL_FLAG_PARSE_ZLIB_HEADER);
    if (!raw_p) { *why = "does not decompress"; return false; }
    Bytes raw(static_cast<uint8_t*>(raw_p), static_cast<uint8_t*>(raw_p) + raw_n);
    mz_free(raw_p);
    *count = replace_all(raw, from, to);
    if (*count == 0) { *out = file; return true; }
    size_t z_n = 0;
    const int flags = static_cast<int>(tdefl_create_comp_flags_from_zip_params(9, 15, MZ_DEFAULT_STRATEGY));   // zlib header, level 9
    void* z_p = tdefl_compress_mem_to_heap(raw.data(), raw.size(), &z_n, flags);
    if (!z_p) { *why = "does not compress"; return false; }
    Bytes z(static_cast<uint8_t*>(z_p), static_cast<uint8_t*>(z_p) + z_n);
    mz_free(z_p);
    // the round trip must give back exactly what was meant to be written
    size_t back_n = 0;
    void* back = tinfl_decompress_mem_to_heap(z.data(), z.size(), &back_n, TINFL_FLAG_PARSE_ZLIB_HEADER);
    const bool same = back && back_n == raw.size() && std::memcmp(back, raw.data(), raw.size()) == 0;
    if (back) mz_free(back);
    if (!same) { *why = "round trip differs"; return false; }
    const size_t new_end = kCmnHeader + z.size();
    if (new_end > 0x7fffffff) { *why = "too large"; return false; }
    out->assign((std::max)(new_end, file.size()), 0);   // as pkp_uuid.py: never shorter than before, zeros after the stream
    std::memcpy(out->data(), file.data(), kCmnHeader);
    std::memcpy(out->data() + kCmnHeader, z.data(), z.size());
    const uint32_t e32 = static_cast<uint32_t>(new_end);
    std::memcpy(out->data() + kCmnEndAt, &e32, 4);
    return true;
}

std::string uuid_str(const uint8_t* u) {
    char s[40];
    std::snprintf(s, sizeof s, "%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x", u[0], u[1], u[2], u[3], u[4], u[5], u[6],
                  u[7], u[8], u[9], u[10], u[11], u[12], u[13], u[14], u[15]);
    return s;
}

// A random version-4 UUID that is neither the shared one nor `avoid`.
void random_uuid(uint8_t* uuid, const uint8_t* avoid) {
    do {
        entropy::fill(uuid, 16);
        uuid[6] = static_cast<uint8_t>((uuid[6] & 0x0F) | 0x40);   // version 4
        uuid[8] = static_cast<uint8_t>((uuid[8] & 0x3F) | 0x80);   // RFC 4122 variant
    } while (std::memcmp(uuid, kShared, 16) == 0 || std::memcmp(uuid, avoid, 16) == 0);
}

enum class Rewrite { Done, NoSave, Pending, NotFound, Failed };

// Replaces `from` with `to` in every place of the account save that holds it (the owner stamps in CMNDAT, G00 and its backup B00, and the
// plain copy in S00/SYDAT), after a copy of the account folder in <save dir>/uuid-backup/<time>/. counts: G00, B00, S00; *backup: the
// copy. Failures are logged with `what` (the caller's name for the log).
Rewrite rewrite_account(const uint8_t* from, const uint8_t* to, const char* what, size_t counts[3], stdfs::path* backup) {
    const stdfs::path root = save_files::account_dir();
    std::error_code ec;
    if (!stdfs::is_directory(root, ec)) return Rewrite::NoSave;
    if (save_files::commit_pending()) {
        NXLOG_W(kTag, "%s: not checked, the save has an interrupted commit (%s.commit) the game finishes first; checked again next start", what,
                u8(root).c_str());
        return Rewrite::Pending;
    }
    struct Part {
        const char* rel;
        bool cmndat;
        size_t count = 0;
        Bytes data;
    };
    Part parts[] = {{"G00/CMNDAT.BIN", true}, {"B00/CMNDAT.BIN", true}, {"S00/SYDAT.BIN", false}};

    size_t total = 0;
    for (Part& pt : parts) {
        const stdfs::path p = root / stdfs::path(pt.rel);
        if (!stdfs::is_regular_file(p, ec)) continue;
        std::string why;
        if (!rewrite(p, pt.cmndat, from, to, &pt.count, &pt.data, &why)) {
            NXLOG_W(kTag, "%s: %s %s; the save is left as it is", what, u8(p).c_str(), why.c_str());
            return Rewrite::Failed;
        }
        total += pt.count;
    }
    for (size_t i = 0; i < 3; ++i) counts[i] = parts[i].count;
    if (total == 0) return Rewrite::NotFound;

    // a copy of the whole account folder first
    std::string error;
    if (!save_files::copy_account("uuid-backup", 0, backup, &error)) {
        NXLOG_E(kTag, "%s: the backup to %s failed (%s); the save is left as it is", what, u8(*backup).c_str(), error.c_str());
        return Rewrite::Failed;
    }

    for (const Part& pt : parts) {
        if (pt.count == 0) continue;
        const stdfs::path p = root / stdfs::path(pt.rel);
        if (write_replace(p, pt.data)) continue;
        const DWORD err = GetLastError();
        // put back what was already written, from the backup
        for (const Part& q : parts) {
            if (q.count == 0) continue;
            std::error_code e2;
            stdfs::copy_file(*backup / stdfs::path(q.rel), root / stdfs::path(q.rel), stdfs::copy_options::overwrite_existing, e2);
        }
        NXLOG_E(kTag, "%s: writing %s failed (Win32 error %lu); the save was put back from %s", what, u8(p).c_str(),
                static_cast<unsigned long>(err), u8(*backup).c_str());
        return Rewrite::Failed;
    }
    return Rewrite::Done;
}

void repair() {
    uint8_t uuid[16];
    random_uuid(uuid, kShared);
    size_t counts[3] = {};
    stdfs::path backup;
    switch (rewrite_account(kShared, uuid, "player UUID", counts, &backup)) {
        case Rewrite::NotFound:
            NXLOG_I(kTag, "player UUID: this save has its own (not the shared one), nothing to repair");
            return;
        case Rewrite::Done:
            NXLOG_W(kTag, "player UUID: this save had %s, the UUID every save made with older builds shares (Link Play refused visits with error "
                    "9005); now %s (%zu places: G00 %zu, B00 %zu, S00 %zu). Backup: %s",
                    uuid_str(kShared).c_str(), uuid_str(uuid).c_str(), counts[0] + counts[1] + counts[2], counts[0], counts[1], counts[2],
                    u8(backup).c_str());
            return;
        case Rewrite::NoSave:   // no save yet: a new game gets a random UUID now
        case Rewrite::Pending:
        case Rewrite::Failed:
            return;
    }
}

}  // namespace

void save_uuid_repair() {
    static std::atomic<bool> done{false};
    if (done.exchange(true)) return;
    if (!settings::get_bool(settings::Key::UuidRepair)) {
        NXLOG_I(kTag, "player UUID: repair off ([pkp] uuid_repair = false)");
        return;
    }
    repair();
}

bool save_uuid_read(uint8_t out[16]) {
    Bytes sys;
    if (!read_all(save_files::account_dir() / "S00" / "SYDAT.BIN", &sys) || sys.size() < kSysUuidAt + 16) return false;
    std::memcpy(out, sys.data() + kSysUuidAt, 16);
    static constexpr uint8_t kZero[16] = {};
    return std::memcmp(out, kZero, 16) != 0;
}

std::string save_uuid_text(const uint8_t* uuid) { return uuid_str(uuid); }

bool save_uuid_renew(uint8_t old_id[16], uint8_t new_id[16], std::string* why) {
    if (!save_uuid_read(old_id)) {
        *why = "the save has no player UUID to read (S00/SYDAT.BIN)";
        return false;
    }
    random_uuid(new_id, old_id);
    size_t counts[3] = {};
    stdfs::path backup;
    switch (rewrite_account(old_id, new_id, "player UUID (new identity)", counts, &backup)) {
        case Rewrite::Done:
            NXLOG_W(kTag, "player UUID: this save had %s, now %s, a new identity (%zu places: G00 %zu, B00 %zu, S00 %zu). Backup: %s",
                    uuid_str(old_id).c_str(), uuid_str(new_id).c_str(), counts[0] + counts[1] + counts[2], counts[0], counts[1], counts[2],
                    u8(backup).c_str());
            return true;
        case Rewrite::NoSave: *why = "there is no save"; return false;
        case Rewrite::Pending: *why = "the save has an interrupted commit the game finishes first"; return false;
        case Rewrite::NotFound: *why = "the UUID of S00/SYDAT.BIN is in none of the save's files"; return false;
        case Rewrite::Failed: *why = "the save could not be rewritten (the log says why)"; return false;
    }
    return false;
}

namespace {
void install(const FeatureInstall&) { save_uuid_repair(); }
}  // namespace

const Feature kSaveUuidFeature = {.name = "save_uuid", .install = &install};

}  // namespace nxrt::games::pkp
