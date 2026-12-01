// SPDX-License-Identifier: GPL-3.0-or-later
package org.recompia.pkp.profiles

import org.recompia.pkp.ui.Ini
import java.io.File

/**
 * The active player's own settings files, as the PC launcher handles them (launcher/src-tauri/src/player_settings.rs). pkp.ini names
 * them for the active player (Profiles.applyActive writes the two keys; without them everything stays in the shared files):
 *   `[play] player_controls = profiles/<id>/controls.ini`   the player's part of controls.ini (runtime play_config_io.cpp)
 *   `[play] player_ini = profiles/<id>/player.ini`          the player's [pkp] keys, layered over pkp.ini (runtime config_load_layer)
 * Paths are relative to the game folder (the game's working directory). Which keys are the player's: [PlayerScopes]. The game reads
 * every key of player.ini over pkp.ini, so a reading here does the same. A player's controls file that is not there yet is made from
 * the shared file's player part, as the game makes it at its start.
 */
object PlayerFiles {
    const val PKP_INI = "pkp.ini"
    const val CONTROLS_INI = "controls.ini"

    enum class Which { PKP, CONTROLS }

    /** The files pkp.ini names (null: not named, so the shared file holds those keys). */
    data class Files(val controls: File? = null, val ini: File? = null)

    /** null for a missing file or one that exists and cannot be read (never written over). */
    private fun read(f: File): Ini? = if (!f.exists()) null else Ini.loadForEdit(f)

    private fun under(dir: File, value: String?): File? {
        val v = value?.trim().orEmpty()
        if (v.isEmpty()) return null
        return File(v).takeIf { it.isAbsolute } ?: File(dir, v)
    }

    private fun sameFile(a: File, b: File): Boolean =
        runCatching { a.canonicalFile == b.canonicalFile }.getOrDefault(false) || a.absoluteFile.normalize() == b.absoluteFile.normalize()

    /** The files pkp.ini names. A player_controls naming the shared controls.ini itself is no second file (as in the game). */
    fun files(dir: File): Files {
        val pkp = read(File(dir, PKP_INI)) ?: return Files()
        val controls = under(dir, pkp.get("play", "player_controls"))?.takeUnless { sameFile(it, File(dir, CONTROLS_INI)) }
        return Files(controls, under(dir, pkp.get("play", "player_ini")))
    }

    /** pkp.ini with the player's file over it: every key of player.ini wins, as in the game (env aside). */
    fun effectivePkp(dir: File): Ini? {
        val shared = read(File(dir, PKP_INI))
        val layer = files(dir).ini?.let(::read)
        return if (shared != null && layer != null) shared.joined(layer) else shared ?: layer
    }

    /** controls.ini as the game reads it: the shared file's part with the player's part over it (from the player's file, or the shared
     *  file as it is while the player's is not there yet). null: there is no shared controls.ini yet. */
    fun effectiveControls(dir: File, scopes: PlayerScopes): Ini? {
        val shared = read(File(dir, CONTROLS_INI)) ?: return null
        val player = files(dir).controls?.let(::read) ?: return shared
        return scopes.controlsSharedPart(shared).joined(scopes.controlsPlayerPart(player))
    }

    /** Where an edit of `[section] key` of [which] goes: the player's file, or null for the shared file. */
    fun route(files: Files, scopes: PlayerScopes, which: Which, section: String, key: String): File? = when (which) {
        Which.PKP -> files.ini.takeIf { scopes.pkp(section, key) == PlayerScopes.Scope.PLAYER }
        Which.CONTROLS -> files.controls.takeIf { scopes.controls(section, key) == PlayerScopes.Scope.PLAYER }
    }

    /** The player's controls file, made from the shared file's player part when it is not there yet. null: no shared controls.ini either. */
    private fun playerControlsOrMade(dir: File, scopes: PlayerScopes, path: File): Ini? =
        read(path) ?: read(File(dir, CONTROLS_INI))?.let(scopes::controlsPlayerPart)

    /** Applies `[section] key = value` edits to a player's file of [which], creating it when missing (player.ini empty, controls from the
     *  shared file's player part). A controls file that cannot be made (no controls.ini yet: the game writes it at its first start) or
     *  a player's file that cannot be read is refused. */
    fun applyTo(dir: File, scopes: PlayerScopes, which: Which, path: File, edits: List<Triple<String, String, String>>) {
        val ini = when (which) {
            Which.CONTROLS -> playerControlsOrMade(dir, scopes, path)
            Which.PKP -> if (path.exists()) Ini.loadForEdit(path) else Ini.empty()
        } ?: throw ProfileError(ProfileError.Kind.UNREADABLE, path.path)
        for ((s, k, v) in edits) ini.set(s, k, v)
        ini.save(path)
    }

    private fun controlsOf(dir: File, id: String) = File(dir, ProfileStore.rel(id, ProfileStore.CONTROLS))
    private fun layerOf(dir: File, id: String) = File(dir, ProfileStore.rel(id, ProfileStore.PLAYER_INI))

    /** A new player [toId] starts with the controls of player [fromId] (bindings, mouse, pad, prompts, timing, tweaks; from the shared
     *  controls.ini while [fromId] has no file of its own) and no player.ini at all, so every [pkp] key, every extra included, reads its
     *  default. A [toId] that already has a controls file keeps it. Nothing to copy (no controls.ini yet): the game makes the file at its
     *  first start. */
    fun seedNewPlayer(dir: File, scopes: PlayerScopes, fromId: String, toId: String) {
        val dest = controlsOf(dir, toId)
        if (dest.exists()) return
        val source = read(controlsOf(dir, fromId)) ?: read(File(dir, CONTROLS_INI)) ?: return
        scopes.controlsPlayerPart(source).save(dest)
    }

    /**
     * The first player [id] takes the player keys that are still in the shared files: the player's [pkp] keys of pkp.ini go to its
     * player.ini (a key it already has keeps its value), the player's sections of controls.ini to its controls file (unless it has one).
     * Only after those files are written are the keys taken out of pkp.ini and controls.ini, so a key left in the shared file cannot
     * become every other player's default (an extra switched off included). Safe to run again: the second run moves nothing.
     */
    fun migrateFirstPlayer(dir: File, scopes: PlayerScopes, id: String) {
        val pkpFile = File(dir, PKP_INI)
        val controlsFile = File(dir, CONTROLS_INI)
        val pkp = read(pkpFile)
        val controls = read(controlsFile)

        // 1. the player's files
        if (pkp != null) {
            val moving = scopes.pkpPlayerPart(pkp)
            if (!moving.isEmpty()) {
                val path = layerOf(dir, id)
                val layer = (if (path.exists()) Ini.loadForEdit(path) else Ini.empty()) ?: throw ProfileError(ProfileError.Kind.UNREADABLE, path.path)
                for ((sk, v) in moving.all()) {
                    val s = sk.substringBefore('.', "")
                    val k = sk.substringAfter('.')
                    if (layer.get(s, k) == null) layer.set(s, k, v)
                }
                layer.save(path)
            }
        }
        val playerControls = controlsOf(dir, id)
        if (controls != null && !playerControls.exists()) scopes.controlsPlayerPart(controls).save(playerControls)

        // 2. out of the shared files, only now
        if (pkp != null) {
            val rest = scopes.pkpSharedPart(pkp)
            if (rest.text() != pkp.text()) rest.save(pkpFile)
        }
        if (controls != null) {
            val rest = scopes.controlsSharedPart(controls)
            if (playerControls.exists() && rest.text() != controls.text()) rest.save(controlsFile)
        }
    }
}
