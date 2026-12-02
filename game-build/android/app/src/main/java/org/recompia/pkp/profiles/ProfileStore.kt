// SPDX-License-Identifier: GPL-3.0-or-later
package org.recompia.pkp.profiles

import android.util.Log
import org.json.JSONArray
import org.json.JSONObject
import org.recompia.pkp.FileWrite
import org.recompia.pkp.Paths
import org.recompia.pkp.ui.Ini
import java.io.File
import java.security.SecureRandom
import java.text.SimpleDateFormat
import java.util.Date
import java.util.Locale
import java.util.TimeZone

/**
 * Where the players live in the game folder, the PC launcher's layout (launcher/src-tauri/src/profile_store.rs), so a game folder
 * copied between a PC and this phone keeps its players. Profiles.kt holds the list logic; this file owns the layout and the files:
 *
 *   <game>/profiles.json                 { "version": 2, "active", "order": [ids], "profiles": [...] }: the list
 *   <game>/profiles/<id>/profile.json    { "id", "name", "uid", "nickname", "net_uid", "launcher": {...} }: one player
 *   <game>/profiles/<id>/controls.ini    the player's controls, <game>/profiles/<id>/player.ini the player keys of pkp.ini (the
 *                                        runtime's content; pkp.ini [play] names them, Profiles.applyActive)
 *
 * profiles.json also keeps version 1's fields (`active` and `profiles`: each player's id, name, uid, nickname and Link Play uid),
 * rewritten from the records at every save, so an older launcher still reads the list. The records are the truth here: `profiles` of a
 * version 2 file is never read. A list an older launcher wrote back has no `version` and is migrated again, its records' values kept.
 *
 * `launcher` is the PC launcher's own per-player values: kept as it is through every write here, never read. Version 1 (the PC launcher
 * 0.8.0 on) kept every record in profiles.json; the first load migrates it as the PC does. Without profiles.json nothing is read or
 * written, and a folder is never removed with its profile. Plain JVM file code (no Context), so it is checked off a phone.
 */
object ProfileStore {
    const val FILE = "profiles.json"
    const val DIR = "profiles"
    const val RECORD = "profile.json"
    const val CONTROLS = "controls.ini"
    const val PLAYER_INI = "player.ini"
    const val DEFAULT_ID = "default"
    private const val VERSION = 2
    /** The runtime's built-in user (saveimport.rs DEFAULT_UID): a new profile must never get it. */
    const val BUILT_IN_UID = "000000000000000141434e4852656370"
    /** The runtime's install Link Play uid (ldn_native.cpp coop_uid_load), in the save folder. */
    private const val COOP_UID_FILE = "coop-uid.txt"
    /** A profile name has at most 24 characters (Profiles.cleanName). */
    const val MAX_NAME = 24
    /** The runtime's own default nickname (games/pkp/core/pkp_core.cpp): what the game is told when pkp.ini names nobody. */
    const val DEFAULT_NICKNAME = "Player"
    private const val PKP_INI = "pkp.ini"

    /** One player. [uid]: [account] uid, 32 hex digits, or empty for the runtime's built-in user; [nickname]: [account] nickname;
     *  [netUid]: [net] uid (Link Play identity), empty only before the first write, which gives it one ([ownNetUid]). */
    data class Profile(val id: String, val name: String, val uid: String, val nickname: String, val netUid: String)

    data class Store(val active: String, val profiles: List<Profile>) {
        fun get(id: String): Profile? = profiles.firstOrNull { it.id == id }
        val activeProfile: Profile get() = get(active) ?: profiles[0]
    }

    /** profiles/<id>/profile.json: the player and the PC launcher's values (null: not taken over by the PC launcher yet). */
    private class Record(val profile: Profile, val launcher: JSONObject?)

    private sealed interface Found {
        data object Missing : Found
        /** does not read or parse, or names no profile that reads ([keepDamaged] copies it aside before it is replaced) */
        data object Damaged : Found
        class V1(val store: Store) : Found
        class V2(val active: String, val records: List<Record>) : Found
    }

    private val rng = SecureRandom()

    /** True when the player has made profiles (profiles.json exists). */
    fun exists(dir: File): Boolean = File(dir, FILE).isFile

    fun folder(dir: File, id: String): File = File(File(dir, DIR), id)

    /** [file] of profile [id] relative to the game folder, with forward slashes (as pkp.ini names it). */
    fun rel(id: String, file: String): String = "$DIR/$id/$file"

    private fun recordFile(dir: File, id: String) = File(folder(dir, id), RECORD)

    /** An id that can be a folder name on every OS: letters, digits, `-` and `_`, 1 to 64 (profile_store.rs safe_id). */
    internal fun safeId(id: String): Boolean =
        id.isNotEmpty() && id.length <= 64 && id.all { it in 'a'..'z' || it in 'A'..'Z' || it in '0'..'9' || it == '-' || it == '_' }

    /** The five fields as strings, all required (the PC's serde reads a record without one as broken). */
    private fun profileOf(j: JSONObject): Profile? {
        fun s(k: String) = j.opt(k) as? String
        return Profile(s("id") ?: return null, s("name") ?: return null, s("uid") ?: return null, s("nickname") ?: return null,
            s("net_uid") ?: return null)
    }

    private fun readJson(f: File): JSONObject? = runCatching { JSONObject(f.readText()) }.getOrNull()

    private fun readRecord(dir: File, id: String): Record? {
        if (!safeId(id)) return null
        val j = readJson(recordFile(dir, id)) ?: return null
        val p = profileOf(j) ?: return null
        val raw = j.opt("launcher")
        // not an object: the PC reads the record as broken
        val launcher = if (raw == null || raw == JSONObject.NULL) null else raw as? JSONObject ?: return null
        return Record(p.copy(id = id), launcher)   // the folder is the id
    }

    private fun find(dir: File): Found {
        val f = File(dir, FILE)
        if (!f.isFile) return Found.Missing
        val j = readJson(f) ?: return Found.Damaged
        if (j.has("version")) {
            val version = j.opt("version") as? Int
            val active = j.opt("active") as? String
            val order = (j.opt("order") as? JSONArray)?.let { a -> (0 until a.length()).map { a.opt(it) as? String ?: return Found.Damaged } }
            if (version == null || version < 0 || active == null || order == null) return Found.Damaged
            // a record that does not read is left out of the list (and its folder alone); with none left, the list is damaged
            val records = order.mapNotNull { id ->
                readRecord(dir, id).also { if (it == null) Log.w(Paths.TAG, "profiles: $RECORD of profile \"$id\" is missing or does not read; the profile is left out.") }
            }
            return if (version == VERSION && records.isNotEmpty()) Found.V2(active, records) else Found.Damaged
        }
        val active = j.opt("active") as? String ?: return Found.Damaged
        val list = j.opt("profiles") as? JSONArray ?: return Found.Damaged
        val profiles = (0 until list.length()).map { i -> (list.opt(i) as? JSONObject)?.let(::profileOf) ?: return Found.Damaged }
        return if (profiles.isEmpty()) Found.Damaged else Found.V1(Store(active, profiles))
    }

    private fun pkpIni(dir: File): Ini = Ini.load(File(dir, PKP_INI))

    /** The profile that stands for what pkp.ini holds now: the existing save. */
    private fun defaultProfile(dir: File): Profile {
        val ini = pkpIni(dir)
        fun get(s: String, k: String) = ini.get(s, k)?.trim().orEmpty()
        // the runtime's own default nickname (an empty key would give the game an empty name)
        val nickname = get("account", "nickname").ifEmpty { DEFAULT_NICKNAME }
        return Profile(DEFAULT_ID, nickname.takeCodePoints(MAX_NAME), get("account", "uid"), nickname, get("net", "uid"))
    }

    /** The stored profiles, or the one default profile when there is none yet (nothing is written then). A version 1 file is migrated
     *  here; if that cannot be written, its profiles are used as they are and the migration runs again at the next load. */
    fun load(dir: File): Store = when (val f = find(dir)) {
        is Found.V2 -> Store(f.active, f.records.map { it.profile })
        is Found.V1 -> try {
            migrate(dir, f.store)
        } catch (e: Exception) {
            Log.w(Paths.TAG, "profiles: the move to one folder per profile failed ($e); profiles.json stays as it was.")
            f.store
        }
        Found.Missing, Found.Damaged -> Store(DEFAULT_ID, listOf(defaultProfile(dir)))
    }

    /** Version 1 to 2: an id that cannot be a folder name gets a new one, every player gets a folder with its record (launcher values
     *  not taken over yet), and the default its own Link Play uid. Then profiles.json is replaced. */
    private fun migrate(dir: File, s: Store): Store {
        var active = s.active
        val profiles = s.profiles.toMutableList()
        for (i in profiles.indices) {
            val id = profiles[i].id
            if (!safeId(id) || profiles.subList(0, i).any { it.id == id }) {
                val fresh = "p" + newUid(takenUids(profiles)).take(8)
                Log.i(Paths.TAG, "profiles: profile \"$id\" gets the id $fresh (its old one cannot be a folder name).")
                if (active == id) active = fresh
                profiles[i] = profiles[i].copy(id = fresh)
            }
        }
        val saved = save(dir, Store(active, profiles))
        Log.i(Paths.TAG, "profiles: moved ${saved.profiles.size} profile(s) to $DIR/<id>/$RECORD.")
        return saved
    }

    private fun takenUids(profiles: List<Profile>) = profiles.flatMap { listOf(it.uid, it.netUid) }

    /** Copies a profiles.json that [load] would not use aside (`profiles.json.damaged-<UTC date-time>`, never an existing name) before
     *  it is replaced: reading it falls back to the default profile, writing over it would lose the names and ids tied to the saves. */
    private fun keepDamaged(dir: File) {
        if (find(dir) != Found.Damaged) return
        val stamp = SimpleDateFormat("yyyyMMdd-HHmmss", Locale.ROOT).apply { timeZone = TimeZone.getTimeZone("UTC") }.format(Date())
        val target = (0 until 1000).map { File(dir, if (it == 0) "$FILE.damaged-$stamp" else "$FILE.damaged-$stamp-${it + 1}") }
            .firstOrNull { !it.exists() } ?: throw ProfileError(ProfileError.Kind.DAMAGED_KEPT)
        try {
            File(dir, FILE).copyTo(target)
        } catch (e: Exception) {
            throw ProfileError(ProfileError.Kind.DAMAGED_KEPT, cause = e)
        }
        Log.w(Paths.TAG, "profiles.json was damaged: a copy is kept as ${target.path}.")
    }

    private fun write(f: File, json: Any) {
        try {
            FileWrite.atomic(f, PrettyJson.write(json))
        } catch (e: Exception) {
            throw ProfileError(ProfileError.Kind.WRITE, f.path, e)
        }
    }

    /** The record in the PC's field order (profile_store.rs Record: the profile's five fields, then `launcher` when there is one). */
    private fun profileFields(p: Profile) =
        listOf("id" to p.id, "name" to p.name, "uid" to p.uid, "nickname" to p.nickname, "net_uid" to p.netUid)

    private fun recordJson(r: Record) =
        PrettyJson.Obj(*(profileFields(r.profile) + listOfNotNull(r.launcher?.let { "launcher" to it })).toTypedArray())

    /** Writes the list: each profile's record (its launcher values kept; a profile without a Link Play uid gets one first), then
     *  profiles.json. A record that would not change is not rewritten. Returns the store as written. */
    fun save(dir: File, s: Store): Store {
        keepDamaged(dir)
        val profiles = s.profiles.toMutableList()
        for (i in profiles.indices) {
            if (profiles[i].netUid.isBlank()) profiles[i] = profiles[i].copy(netUid = ownNetUid(dir, takenUids(profiles)))
            val p = profiles[i]
            if (!safeId(p.id)) throw ProfileError(ProfileError.Kind.WRITE, p.id)   // an id that cannot be a folder name
            val old = readRecord(dir, p.id)
            if (old?.profile != p) write(recordFile(dir, p.id), recordJson(Record(p, old?.launcher)))
        }
        // version 1's `profiles` beside the list, for an older launcher (never read here)
        val v1 = profiles.map { PrettyJson.Obj(*profileFields(it).toTypedArray()) }
        write(File(dir, FILE), PrettyJson.Obj("version" to VERSION, "active" to s.active, "order" to profiles.map { it.id }, "profiles" to v1))
        return Store(s.active, profiles)
    }

    /** The PC launcher's values of profile [id] (null: none, or not taken over yet). */
    fun launcherOf(dir: File, id: String): JSONObject? = readRecord(dir, id)?.launcher

    /** Sets profile [id]'s PC launcher values (profile_store.rs set_launcher); the record is not rewritten when they are the same. */
    fun setLauncher(dir: File, id: String, launcher: JSONObject) {
        val r = readRecord(dir, id) ?: throw ProfileError(ProfileError.Kind.NOT_FOUND, id)
        if (r.launcher?.toString() == launcher.toString()) return
        write(recordFile(dir, id), recordJson(Record(r.profile, launcher)))
    }

    /** The folder the runtime keeps its saves in: pkp.ini [fs] save_dir (relative: to the game folder), else `save` (paths.rs). */
    fun saveDir(dir: File): File {
        val v = pkpIni(dir).get("fs", "save_dir")?.trim().orEmpty()
        if (v.isEmpty()) return File(dir, "save")
        return File(v).takeIf { it.isAbsolute } ?: File(dir, v)
    }

    /** The Link Play uid a profile without one gets: the install's own (coop-uid.txt in the save folder, which the runtime used for it
     *  until now, so the default profile keeps its identity), else a new one. */
    private fun ownNetUid(dir: File, taken: List<String>): String {
        val own = runCatching { File(saveDir(dir), COOP_UID_FILE).readText() }.getOrDefault("").trimEnd('\r', '\n', ' ')
        // the runtime's own test (ldn_native.cpp coop_uid_load: 32 hex digits, not all zero)
        val valid = own.length == 32 && own.all { it.isHex() } && own.any { it != '0' }
        if (valid && taken.none { it.equals(own, true) }) return own
        return newUid(taken)
    }

    private fun Char.isHex() = this in '0'..'9' || this in 'a'..'f' || this in 'A'..'F'

    /** A new account or Link Play uid, none of [taken]: 32 hex digits from the OS random source, neither half zero (no valid account
     *  uid for the game), never the built-in user (it belongs to the default). Also the co-op saves' ids (Coop). */
    fun newUid(taken: Collection<String>): String {
        while (true) {
            val b = ByteArray(16).also { rng.nextBytes(it) }
            val u = b.joinToString("") { "%02x".format(it.toInt() and 0xff) }
            if (u.take(16) != "0".repeat(16) && u.drop(16) != "0".repeat(16) && u != BUILT_IN_UID && taken.none { it.equals(u, true) }) return u
        }
    }

    /** The first [n] characters (code points, as Rust counts them). */
    internal fun String.takeCodePoints(n: Int): String = if (codePointCount(0, length) <= n) this else substring(0, offsetByCodePoints(0, n))
}
