// SPDX-License-Identifier: GPL-3.0-or-later
package org.recompia.pkp.profiles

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

    fun add(dir: File, name: String): Store {
        val n = cleanName(name)
        val s = load(dir)
        if (taken(s, n, null)) throw ProfileError(ProfileError.Kind.NAME_TAKEN, n)
        val uids = s.profiles.flatMap { listOf(it.uid, it.netUid) }
        val uid = ProfileStore.newUid(uids)
        val netUid = ProfileStore.newUid(uids)
        return save(dir, Store(s.active, s.profiles + Profile("p" + uid.take(8), n, uid, nicknameOf(n), netUid)))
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
    fun remove(dir: File, id: String): Store {
        val s = load(dir)
        if (id == DEFAULT_ID) throw ProfileError(ProfileError.Kind.FIRST_STAYS)
        if (s.get(id) == null) throw ProfileError(ProfileError.Kind.NOT_FOUND, id)
        val saved = save(dir, Store(if (s.active == id) DEFAULT_ID else s.active, s.profiles.filter { it.id != id }))
        applyActive(dir)
        return saved
    }

    fun select(dir: File, id: String): Store {
        val s = load(dir)
        if (s.get(id) == null) throw ProfileError(ProfileError.Kind.NOT_FOUND, id)
        val saved = save(dir, s.copy(active = id))
        applyActive(dir)
        return saved
    }

    /** pkp.ini [play] keys that name the active player's files, relative to the game folder (ProfileStore). Only the names are written
     *  here: what is in the files is the runtime's. */
    private val POINTERS = listOf("player_controls" to ProfileStore.CONTROLS, "player_ini" to ProfileStore.PLAYER_INI)

    /** Writes the active profile's uid, nickname and Link Play uid into pkp.ini, and the names of its files. Until the player has made
     *  a profile only the file names are removed, if there are any (a profiles.json deleted by hand). A pkp.ini that exists and cannot
     *  be read is refused, never written over. */
    fun applyActive(dir: File) {
        val path = File(dir, PlayerFiles.PKP_INI)
        if (!ProfileStore.exists(dir)) {
            if (!path.isFile) return
            val ini = Ini.loadForEdit(path) ?: return   // nothing to remove from a file that cannot be read; a start goes on as before
            var changed = false
            for ((key, _) in POINTERS) changed = ini.removeEvery("play", key) or changed
            if (changed) ini.save(path)
            return
        }
        val p = load(dir).activeProfile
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
