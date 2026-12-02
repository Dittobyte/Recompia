// SPDX-License-Identifier: GPL-3.0-or-later
package org.recompia.pkp.profiles

import android.util.Log
import org.recompia.pkp.Paths
import org.recompia.pkp.profiles.ProfileStore.DEFAULT_ID
import org.recompia.pkp.profiles.ProfileStore.MAX_NAME
import org.recompia.pkp.profiles.ProfileStore.Profile
import org.recompia.pkp.profiles.ProfileStore.Store
import org.recompia.pkp.profiles.ProfileStore.load
import org.recompia.pkp.profiles.ProfileStore.save
import org.recompia.pkp.ui.Ini
import java.io.File

/**
 * Players: several people, each with their own save, on one game folder: the PC launcher's list logic (launcher/src-tauri/src/profiles.rs).
 * The game keeps an account save at <save_dir>/account/<uid>/, and the uid comes from pkp.ini [account] uid. A profile is a name plus
 * the uid, nickname and Link Play uid ([net] uid) to write there, so a second profile is a second save folder inside the same save
 * folder. Where a profile's files live is ProfileStore.
 *
 * Nothing changes for a player who never adds a profile: without profiles.json no key is touched. The first profile ("default") captures
 * what pkp.ini holds today, so the existing save stays the default profile's. Removing a profile only drops the entry: its folder and
 * save folder stay on disk.
 */
object Profiles {
    /** nn::account::Nickname holds 32 bytes. */
    private const val MAX_NICK_BYTES = 32

    /** A name a player can see in a list: trimmed, 1 to 24 characters, no control characters. */
    fun cleanName(raw: String): String {
        val n = raw.trim()
        if (n.isEmpty()) throw ProfileError(ProfileError.Kind.NAME_EMPTY)
        if (n.codePointCount(0, n.length) > MAX_NAME) throw ProfileError(ProfileError.Kind.NAME_TOO_LONG, MAX_NAME.toString())
        if (n.codePoints().anyMatch { Character.isISOControl(it) }) throw ProfileError(ProfileError.Kind.NAME_CONTROL)
        return n
    }

    /** The name cut to 32 UTF-8 bytes on a character boundary. */
    fun nicknameOf(name: String): String {
        val out = StringBuilder()
        var bytes = 0
        var i = 0
        while (i < name.length) {
            val cp = name.codePointAt(i)
            val n = String(Character.toChars(cp)).toByteArray(Charsets.UTF_8).size
            if (bytes + n > MAX_NICK_BYTES) break
            out.appendCodePoint(cp)
            bytes += n
            i += Character.charCount(cp)
        }
        return out.toString()
    }

    /** ASCII case only, as the PC compares (so "Ä" and "ä" can both exist). */
    private fun asciiEq(a: String, b: String) = a.length == b.length && a.indices.all { i ->
        val x = a[i]; val y = b[i]
        x == y || (x.code < 128 && y.code < 128 && x.lowercaseChar() == y.lowercaseChar())
    }

    private fun taken(s: Store, name: String, except: String?) = s.profiles.any { it.id != except && asciiEq(it.name, name) }

    /** The shape of a profile id: the first profile's, or the one [add] makes ("p" and 8 lower-case hex digits). */
    fun isId(s: String): Boolean = s == DEFAULT_ID || (s.length == 9 && s[0] == 'p' && s.drop(1).all { it in '0'..'9' || it in 'a'..'f' })

    /** A new profile. The player who is active now keeps what they have ([takeOverShared]: on the first add, the first profile gets its
     *  copies of today's settings), and the new one starts with that player's controls and every other player setting at its default
     *  (PlayerFiles.seedNewPlayer), its files written before it is in the list. */
    fun add(dir: File, scopes: PlayerScopes, name: String): Store {
        val n = cleanName(name)
        val s = load(dir)
        if (taken(s, n, null)) throw ProfileError(ProfileError.Kind.NAME_TAKEN, n)
        takeOverShared(dir, scopes, s)
        val uids = s.profiles.flatMap { listOf(it.uid, it.netUid) }
        val uid = ProfileStore.newUid(uids)
        val netUid = ProfileStore.newUid(uids)
        val id = "p" + uid.take(8)
        PlayerFiles.seedNewPlayer(dir, scopes, s.activeProfile.id, id)
        return save(dir, Store(s.active, s.profiles + Profile(id, n, uid, nicknameOf(n), netUid)))
    }

    fun rename(dir: File, id: String, name: String): Store {
        val n = cleanName(name)
        val s = load(dir)
        if (taken(s, n, id)) throw ProfileError(ProfileError.Kind.NAME_TAKEN, n)
        val p = s.get(id) ?: throw ProfileError(ProfileError.Kind.NOT_FOUND, id)
        // the nickname the game shows follows the name, except for the default profile's own nickname if the player set one
        val nick = if (p.nickname.isEmpty() || p.nickname == nicknameOf(p.name)) nicknameOf(n) else p.nickname
        return save(dir, s.copy(profiles = s.profiles.map { if (it.id == id) it.copy(name = n, nickname = nick) else it }))
    }

    /** Drops the entry only; its save folder stays on disk. The first profile (the existing save) cannot be removed. */
    fun remove(dir: File, scopes: PlayerScopes, id: String): Store {
        val s = load(dir)
        if (id == DEFAULT_ID) throw ProfileError(ProfileError.Kind.FIRST_STAYS)
        if (s.get(id) == null) throw ProfileError(ProfileError.Kind.NOT_FOUND, id)
        val saved = save(dir, Store(if (s.active == id) DEFAULT_ID else s.active, s.profiles.filter { it.id != id }))
        applyActive(dir, scopes)
        return saved
    }

    fun select(dir: File, scopes: PlayerScopes, id: String): Store {
        val s = load(dir)
        if (s.get(id) == null) throw ProfileError(ProfileError.Kind.NOT_FOUND, id)
        val saved = save(dir, s.copy(active = id))
        applyActive(dir, scopes)
        return saved
    }

    /** Before pkp.ini names a player's files, the player has them, so the game never reads that player's keys from files that miss
     *  them. A player without a player.ini played before the files were split (the first profile when profiles come into being, every
     *  profile of a version 1 list, one an older launcher added: they all shared the shared files): it gets copies of the shared files'
     *  player keys (PlayerFiles.migrateFirstPlayer; the shared files are not changed). A player added here has its own files already
     *  ([add]). Safe to run again. (The PC launcher also copies the achievements so far to the first profile here; this app does not
     *  handle the achievements mod's files, and the mod makes the same copy itself at its first start.) */
    private fun takeOverShared(dir: File, scopes: PlayerScopes, s: Store) {
        // an id that cannot be a folder name is only there while a version 1 list could not be migrated: no files for it then
        for (p in s.profiles.filter { ProfileStore.safeId(it.id) && !PlayerFiles.hasPlayerIni(dir, it.id) }) {
            PlayerFiles.migrateFirstPlayer(dir, scopes, p.id)
            Log.i(Paths.TAG, "profiles: profile ${p.id} got copies of the shared settings files' player keys.")
        }
    }

    /** pkp.ini [play] keys that name the active player's files, relative to the game folder (ProfileStore). Only the names are written
     *  here: what is in the files is the runtime's. */
    private val POINTERS = listOf("player_controls" to ProfileStore.CONTROLS, "player_ini" to ProfileStore.PLAYER_INI)

    /** Writes the active profile's uid, nickname and Link Play uid into pkp.ini, and the names of its files. Until the player has made
     *  a profile only the file names are removed, if there are any (a profiles.json deleted by hand). A pkp.ini that exists and cannot
     *  be read is refused, never written over. Every player gets its own files first ([takeOverShared]). */
    fun applyActive(dir: File, scopes: PlayerScopes) {
        val path = File(dir, PlayerFiles.PKP_INI)
        if (!ProfileStore.exists(dir)) {
            if (!path.isFile) return
            val ini = Ini.loadForEdit(path) ?: return   // nothing to remove from a file that cannot be read; a start goes on as before
            var changed = false
            for ((key, _) in POINTERS) changed = ini.removeEvery("play", key) or changed
            if (changed) ini.save(path)
            return
        }
        val s = load(dir)
        takeOverShared(dir, scopes, s)
        val p = s.activeProfile
        val ini = (if (path.exists()) Ini.loadForEdit(path) else Ini.empty()) ?: throw ProfileError(ProfileError.Kind.UNREADABLE, path.path)
        var changed = !path.exists()
        for ((sec, key, v) in listOf(Triple("account", "uid", p.uid), Triple("account", "nickname", p.nickname), Triple("net", "uid", p.netUid))) {
            val cur = ini.get(sec, key).orEmpty().trim()
            // a key the profile leaves empty is not created, but one left by another profile is cleared
            if (cur != v && !(cur.isEmpty() && v.isEmpty())) { ini.set(sec, key, v); changed = true }
        }
        for ((key, file) in POINTERS) {
            val v = ProfileStore.rel(p.id, file)
            if (ini.get("play", key)?.trim() != v) { ini.set("play", key, v); changed = true }
        }
        if (changed) ini.save(path)
    }
}
