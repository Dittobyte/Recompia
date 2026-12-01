// SPDX-License-Identifier: GPL-3.0-or-later
package org.recompia.pkp.profiles

import org.json.JSONObject
import org.recompia.pkp.profiles.ProfileStore.Store
import java.io.File

/**
 * What the app's players screens do to the game folder, the PC launcher's profile commands (launcher/src-tauri/src/profile_cmds.rs) on
 * top of the list logic (Profiles). The caller holds the ini lock and has checked that neither the game nor a build runs.
 */
object PlayerChanges {
    /** What a new player takes from the player who was active when it was added (config.rs NEW_PLAYER_KEEPS); every other value of the
     *  PC launcher starts at its default. */
    private val NEW_PLAYER_KEEPS = listOf("theme")

    /**
     * Adds a player. The first add makes profiles.json: the existing save becomes the first player's, its pkp.ini names that player's
     * files, and the player keys still in the shared files move into them (PlayerFiles.migrateFirstPlayer, PROFILES-PLAN 3.3), so a
     * new player starts with every [pkp] key at its default (extras ON) instead of the first player's choices. The new player copies
     * the active player's controls (PlayerFiles.seedNewPlayer, PROFILES-PLAN 3.2). Nothing is switched: the active player stays.
     */
    fun add(dir: File, scopes: PlayerScopes, name: String): Store {
        val first = !ProfileStore.exists(dir)
        val from = ProfileStore.load(dir).active
        val s = Profiles.add(dir, name)
        val added = s.profiles.last()
        ProfileStore.launcherOf(dir, from)?.let { current ->
            val keeps = JSONObject()
            for (k in NEW_PLAYER_KEEPS) if (current.has(k)) keeps.put(k, current.get(k))
            ProfileStore.setLauncher(dir, added.id, keeps)
        }
        if (first) {
            Profiles.applyActive(dir)   // the names first: a cut-off move never leaves the first player's keys where nobody reads them
            PlayerFiles.migrateFirstPlayer(dir, scopes, from)
        }
        PlayerFiles.seedNewPlayer(dir, scopes, from, added.id)
        return s
    }

    fun rename(dir: File, id: String, name: String): Store = Profiles.rename(dir, id, name).also { Profiles.applyActive(dir) }

    fun remove(dir: File, id: String): Store = Profiles.remove(dir, id)

    fun select(dir: File, id: String): Store = Profiles.select(dir, id)

    /** Before a singleplayer start (play_run.rs prepare_singleplayer): pkp.ini names the active player, or the game could start on
     *  another player's account and save (a pick on the PC, or a folder copied from one). */
    fun beforePlay(dir: File) = Profiles.applyActive(dir)
}
