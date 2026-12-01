// SPDX-License-Identifier: GPL-3.0-or-later
package org.recompia.pkp.profiles

import org.recompia.pkp.ui.Ini
import java.io.File

/**
 * The active player's own save, for the save screens once there are players. The runtime keeps an account save at
 * <save>/account/<key>/ (the committed folder) with <key>.meta beside it, and while it runs work folders (<key>.work.<pid>), journals
 * (<key>.journal.<pid>) and, for a commit in flight, <key>.commit. The key comes from the [account] uid it plays (the PC launcher's
 * saveimport.rs account_key_of; an empty uid is the runtime's built-in user). Without profiles.json the screens keep working on the
 * whole save folder ([activeKey] is null), as before; with it they only ever touch the active player's entries, never another
 * player's. Plain JVM file code (no Context), so it is checked off a phone.
 */
object PlayerSaves {
    private const val ACCOUNT = "account"
    private val SAVE_PARTS = listOf("B00", "G00", "S00")
    /** Program id of the game (little-endian in the save attribute) and the account save's size (games/pkp/core/pkp_core.cpp). */
    private const val PROGRAM_ID = 0x0400A3A01EE4C000L
    private const val ACCOUNT_SAVE_SIZE = 0x400_0000L

    /** The account folder name of a uid: each u64 half little-endian (saveimport.rs uid_key). Null when it is not 32 hex digits. */
    fun uidKey(uidHex: String): String? {
        val h = uidHex.trim()
        if (h.length != 32 || !h.all { it in '0'..'9' || it in 'a'..'f' || it in 'A'..'F' }) return null
        fun le(s: String) = java.lang.Long.parseUnsignedLong(s, 16).let { v -> (0 until 8).joinToString("") { "%02x".format((v ushr (8 * it)) and 0xff) } }
        return le(h.substring(0, 16)) + le(h.substring(16))
    }

    /** The folder the runtime plays for [account] uid: that uid's, or the built-in user's when it is empty (or not a uid). */
    fun accountKeyOf(uidHex: String): String = uidKey(uidHex) ?: uidKey(ProfileStore.BUILT_IN_UID)!!

    /** The active player's account folder name, or null without profiles (the screens then work on the whole save folder). */
    fun activeKey(dir: File): String? = synchronized(Ini.FILES_LOCK) {
        if (!ProfileStore.exists(dir)) null else accountKeyOf(ProfileStore.load(dir).activeProfile.uid)
    }

    private fun account(saveDir: File) = File(saveDir, ACCOUNT)

    /** The player's committed folder. */
    fun folder(saveDir: File, key: String) = File(account(saveDir), key)

    /** The player's committed folder and the leftovers of a running or cut-off game (not the .meta). */
    private fun entries(saveDir: File, key: String): List<File> {
        val stem = "$key."
        val leftovers = account(saveDir).listFiles().orEmpty().filter { f ->
            val rest = f.name.removePrefix(stem)
            rest != f.name && (rest.startsWith("work.") || rest.startsWith("journal.") || rest == "commit")
        }
        return listOfNotNull(folder(saveDir, key).takeIf { it.exists() }) + leftovers
    }

    private fun meta(saveDir: File, key: String) = File(account(saveDir), "$key.meta")

    /** Bytes of the player's save. */
    fun size(saveDir: File, key: String): Long =
        (entries(saveDir, key) + meta(saveDir, key)).sumOf { root -> root.walkTopDown().filter { it.isFile }.sumOf { it.length() } }

    /** Deletes the player's save (its folder, .meta and leftovers); every other player's stays. */
    fun delete(saveDir: File, key: String) {
        for (f in entries(saveDir, key) + meta(saveDir, key)) f.deleteRecursively()
    }

    /** The files of an export of the player's save: zip name (under `save/`, the save folder's own layout, so it imports anywhere as a
     *  save folder) and file. */
    fun exportFiles(saveDir: File, key: String): List<Pair<String, File>> {
        val files = folder(saveDir, key).walkTopDown().filter { it.isFile }.toList() + listOfNotNull(meta(saveDir, key).takeIf { it.isFile })
        return files.map { "save/" + it.relativeTo(saveDir).invariantSeparatorsPath to it }
    }

    private fun isSaveFolder(d: File) = File(d, "G00").isDirectory && File(d, "S00").isDirectory

    /** The one player's save in an unpacked zip [content] (a save folder's layout, or a save itself): the save itself, the folder of
     *  [key] in it, or its only account folder. Null when there is none, or several and none of them is [key]'s. */
    fun sourceIn(content: File, key: String): File? {
        if (isSaveFolder(content)) return content
        val acc = File(content, ACCOUNT)
        if (isSaveFolder(File(acc, key))) return File(acc, key)
        return acc.listFiles().orEmpty().filter { it.isDirectory && !it.name.contains('.') && isSaveFolder(it) }.singleOrNull()
    }

    /**
     * Puts [src] (a folder holding G00 and S00, optionally B00, in the app's own unpack folder: its parts are moved, not copied) in place
     * as the player's committed save (saveimport.rs import). The player's current save and its leftovers move to
     * [backup]/account/ first, its .meta copied there (never deleted); no other player's entry is touched. A .meta is written when the
     * player has none, so the runtime sees the save. Returns whether there was a save to move aside.
     */
    fun importInto(saveDir: File, key: String, src: File, backup: File, stamp: String): Boolean {
        val acc = account(saveDir).apply { mkdirs() }
        // 1. stage the parts beside the folder; a failure here changes nothing
        val stage = File(acc, "$key.import-$stamp").apply { deleteRecursively(); mkdirs() }
        for (part in SAVE_PARTS) {
            val from = File(src, part)
            if (from.isDirectory && !from.renameTo(File(stage, part))) { stage.deleteRecursively(); error("cannot stage $from") }
        }
        // 2. the old save aside
        val old = entries(saveDir, key)
        val bacc = File(backup, ACCOUNT)
        if (old.isNotEmpty()) {
            bacc.mkdirs()
            val moved = mutableListOf<File>()
            for (f in old) {
                if (!f.renameTo(File(bacc, f.name))) {
                    moved.forEach { File(bacc, it.name).renameTo(it) }
                    stage.deleteRecursively()
                    error("cannot move $f to $bacc")
                }
                moved += f
            }
            meta(saveDir, key).takeIf { it.isFile }?.copyTo(File(bacc, "$key.meta"), overwrite = true)
        }
        // 3. the staged copy becomes the committed folder
        val root = folder(saveDir, key)
        if (!stage.renameTo(root)) {
            old.forEach { File(bacc, it.name).renameTo(it) }
            stage.deleteRecursively()
            error("cannot move the imported save into place")
        }
        // 4. the .meta the runtime needs to see the save (an existing one is kept: it carries the game's size and owner)
        val m = meta(saveDir, key)
        if (!m.isFile) org.recompia.pkp.FileWrite.atomic(m, metaText(key))
        return old.isNotEmpty()
    }

    /** saveimport.rs meta_text: attr = app id, uid, system id 0, type 1, rank 0, index 0, padding (64 bytes), as the runtime writes it. */
    internal fun metaText(key: String): String {
        val app = (0 until 8).joinToString("") { "%02x".format((PROGRAM_ID ushr (8 * it)) and 0xff) }
        val attr = app + key + "00".repeat(8) + "01" + "00".repeat(31)
        return "size=$ACCOUNT_SAVE_SIZE\njournal=$ACCOUNT_SAVE_SIZE\nowner=${java.lang.Long.toHexString(PROGRAM_ID)}\nattr=$attr\n"
    }
}
