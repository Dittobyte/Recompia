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
     * Adds a player (Profiles.add: the players there have their copies of the shared files' player keys first, the new one gets an empty
     * player.ini and the active player's controls). The first add makes profiles.json, the existing save the first player's, and pkp.ini
     * names that player's files. Nothing is switched: the active player stays.
     */
    fun add(dir: File, scopes: PlayerScopes, name: String): Store {
        val from = ProfileStore.load(dir).active
        val s = Profiles.add(dir, scopes, name)
        val added = s.profiles.last()
        ProfileStore.launcherOf(dir, from)?.let { current ->
            val keeps = JSONObject()
            for (k in NEW_PLAYER_KEEPS) if (current.has(k)) keeps.put(k, current.get(k))
            ProfileStore.setLauncher(dir, added.id, keeps)
        }
        Profiles.applyActive(dir, scopes)
        return s
    }

    fun rename(dir: File, scopes: PlayerScopes, id: String, name: String): Store =
        Profiles.rename(dir, id, name).also { Profiles.applyActive(dir, scopes) }

    fun remove(dir: File, scopes: PlayerScopes, id: String): Store = Profiles.remove(dir, scopes, id)

    fun select(dir: File, scopes: PlayerScopes, id: String): Store = Profiles.select(dir, scopes, id)

    /** Before a singleplayer start (play_run.rs prepare_singleplayer): pkp.ini names the active player, or the game could start on
     *  another player's account and save (a pick on the PC, or a folder copied from one). */
    fun beforePlay(dir: File, scopes: PlayerScopes) = Profiles.applyActive(dir, scopes)
}
