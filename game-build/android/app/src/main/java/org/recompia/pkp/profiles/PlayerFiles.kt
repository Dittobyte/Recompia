// SPDX-License-Identifier: GPL-3.0-or-later
package org.recompia.pkp.profiles

import org.recompia.pkp.ui.Ini
import java.io.File

/**
 * The active player's own settings files, as the PC launcher handles them (launcher/src-tauri/src/player_settings.rs). pkp.ini names
 * them for the active player (Profiles.applyActive writes the two keys; without them everything stays in the shared files):
 *   `[play] player_controls = profiles/<id>/controls.ini`   the player's part of controls.ini (runtime play_config_io.cpp)
 *   `[play] player_ini = profiles/<id>/player.ini`          the player's [pkp] keys, layered over pkp.ini (runtime config_load_layer)
 * Paths are relative to the game folder (the game's working directory). Which keys are the player's: [PlayerScopes].
 *
 * Copy, never move: an older release reads the shared files only, so they keep every value they had. Once a player's file is named,
 * the player's keys are read from it alone (the game's rule) and written only there; the shared files' copies of them stay as they
 * were and are used only to make a file that is not there yet (a controls file from the shared file's player sections, as the game
 * makes it at its start; player.ini by [migrateFirstPlayer]).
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

    /** pkp.ini as the game reads it (env aside). With a player's file named: pkp.ini without the player's keys, and the player's file
     *  over it (a player key it lacks reads its default, as in the game, whatever pkp.ini still holds of it). Without one: pkp.ini as
     *  it is. */
    fun effectivePkp(dir: File, scopes: PlayerScopes): Ini? {
        val shared = read(File(dir, PKP_INI))
        val layerPath = files(dir).ini ?: return shared
        val rest = shared?.let(scopes::pkpSharedPart)
        val layer = read(layerPath)
        return if (rest != null && layer != null) rest.joined(layer) else rest ?: layer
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

    /** Whether player [id] has its player.ini: a player who has one is past [seedNewPlayer] or [migrateFirstPlayer]. */
    fun hasPlayerIni(dir: File, id: String): Boolean = layerOf(dir, id).exists()

    /** A new player [toId] starts with the controls of player [fromId] (bindings, mouse, pad, prompts, timing, tweaks; from the shared
     *  controls.ini while [fromId] has no file of its own) and an empty player.ini, so every [pkp] key, every extra included, reads its
     *  default (the game reads none of them from pkp.ini once player.ini is named). A file [toId] already has is kept. No controls.ini
     *  yet: the game makes the controls file at its first start. */
    fun seedNewPlayer(dir: File, scopes: PlayerScopes, fromId: String, toId: String) {
        val layer = layerOf(dir, toId)
        if (!layer.exists()) Ini.empty().save(layer)
        val dest = controlsOf(dir, toId)
        if (dest.exists()) return
        val source = read(controlsOf(dir, fromId)) ?: read(File(dir, CONTROLS_INI)) ?: return
        scopes.controlsPlayerPart(source).save(dest)
    }

    /**
     * A player who played before the files were split (the first profile, and every profile of a version 1 list: they all shared the
     * shared files) gets copies of the player keys the shared files hold: pkp.ini's player [pkp] keys become its player.ini (empty when
     * there are none), controls.ini's player sections its controls file. Copies only: pkp.ini and controls.ini are not changed, so an
     * older release still reads every value there. A file the player already has is kept as it is, so running it again changes nothing.
     * Done before pkp.ini names the files (Profiles.applyActive), so the game never reads the player's keys from a file that misses them.
     * A pkp.ini that exists and cannot be read is refused (an empty player.ini would lose the player's keys).
     */
    fun migrateFirstPlayer(dir: File, scopes: PlayerScopes, id: String) {
        val layer = layerOf(dir, id)
        if (!layer.exists()) {
            val pkpFile = File(dir, PKP_INI)
            val pkp = if (pkpFile.exists()) read(pkpFile) ?: throw ProfileError(ProfileError.Kind.UNREADABLE, pkpFile.path) else null
            (pkp?.let(scopes::pkpPlayerPart) ?: Ini.empty()).save(layer)
        }
        val controls = controlsOf(dir, id)
        if (!controls.exists()) read(File(dir, CONTROLS_INI))?.let { scopes.controlsPlayerPart(it).save(controls) }
    }
}
