// SPDX-License-Identifier: GPL-3.0-or-later
package org.recompia.pkp.ui

import android.content.Context
import android.util.Log
import org.recompia.pkp.Paths
import org.recompia.pkp.R
import org.recompia.pkp.build.BuildService
import org.recompia.pkp.profiles.PlayerChanges
import org.recompia.pkp.profiles.PlayerScopes
import org.recompia.pkp.profiles.ProfileError
import org.recompia.pkp.profiles.ProfileStore

/** The app's side of the players (org.recompia.pkp.profiles): the schemas' scopes, the guard and lock around a change, and the texts. */
object Players {
    @Volatile private var cached: PlayerScopes? = null

    /** Whose each key is, from the schemas packed into the APK (app/build.gradle.kts uiAssets). */
    fun scopes(ctx: Context): PlayerScopes = cached ?: PlayerScopes(AppViewModel.readText(ctx, "controls_schema.json"),
        AppViewModel.readText(ctx, "pkp_ini_schema.json")).also { cached = it }

    /** The players of the game folder (one, the existing save, while there is no profiles.json; nothing is written). */
    fun list(): ProfileStore.Store = synchronized(Ini.FILES_LOCK) { ProfileStore.load(Paths.dataRoot) }

    /** Runs a change of players: refused while the game or a build runs (both read pkp.ini and the players' files, profile_cmds.rs
     *  profiles_guard), under the ini lock so no other edit of pkp.ini is lost or loses this one. */
    fun <T> change(ctx: Context, what: String, op: () -> T): T {
        if (GameSession.gameRunning(ctx) || BuildService.flow.value.active) throw ProfileError(ProfileError.Kind.BUSY)
        return synchronized(Ini.FILES_LOCK) {
            Log.i(Paths.TAG, "players: $what")
            op()
        }
    }

    /** Before a singleplayer start: pkp.ini names the active player (PlayerChanges.beforePlay). Null when it does, else why not. */
    fun beforePlay(ctx: Context): String? = try {
        synchronized(Ini.FILES_LOCK) { PlayerChanges.beforePlay(Paths.dataRoot, scopes(ctx)) }
        null
    } catch (e: ProfileError) {
        Log.w(Paths.TAG, "players: the active player could not be written to pkp.ini before the start", e)
        text(ctx, e)
    }

    fun text(ctx: Context, e: Throwable): String {
        if (e !is ProfileError) return e.message ?: e.javaClass.simpleName
        return when (e.kind) {
            ProfileError.Kind.NAME_EMPTY -> ctx.getString(R.string.ui_players_err_empty)
            ProfileError.Kind.NAME_TOO_LONG -> ctx.getString(R.string.ui_players_err_long, ProfileStore.MAX_NAME)
            ProfileError.Kind.NAME_CONTROL -> ctx.getString(R.string.ui_players_err_control)
            ProfileError.Kind.NAME_TAKEN -> ctx.getString(R.string.ui_players_err_taken, e.arg)
            ProfileError.Kind.NOT_FOUND -> ctx.getString(R.string.ui_players_err_not_found)
            ProfileError.Kind.FIRST_STAYS -> ctx.getString(R.string.ui_players_err_first)
            ProfileError.Kind.DAMAGED_KEPT -> ctx.getString(R.string.ui_players_err_damaged)
            ProfileError.Kind.BUSY -> ctx.getString(R.string.ui_players_err_busy)
            ProfileError.Kind.UNREADABLE -> ctx.getString(R.string.ui_players_err_unreadable, e.arg)
            ProfileError.Kind.WRITE -> ctx.getString(R.string.ui_players_err_write, e.arg)
        }
    }
}
