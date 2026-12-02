// SPDX-License-Identifier: GPL-3.0-or-later
package org.recompia.pkp.ui

import android.app.Application
import androidx.lifecycle.AndroidViewModel
import androidx.lifecycle.viewModelScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext
import org.recompia.pkp.Paths
import org.recompia.pkp.profiles.PlayerChanges
import org.recompia.pkp.profiles.ProfileStore

/** The players screens' state: the list (read again on every resume: a PC may have changed the folder), and the last refusal. */
data class PlayersUi(
    val store: ProfileStore.Store? = null,
    /** false: no profiles.json, the one player is today's save and nothing is shown as a choice */
    val made: Boolean = false,
    val working: Boolean = false,
    val error: String? = null,
) {
    val active: ProfileStore.Profile? get() = store?.activeProfile
    /** "Who's playing?" is asked at app start with two players or more (PROFILES-PLAN 3.7). */
    val ask: Boolean get() = made && (store?.profiles?.size ?: 0) >= 2
}

class PlayersViewModel(app: Application) : AndroidViewModel(app) {
    private val _ui = MutableStateFlow(PlayersUi())
    val ui: StateFlow<PlayersUi> = _ui.asStateFlow()

    fun refresh() = viewModelScope.launch {
        val (store, made) = withContext(Dispatchers.IO) {
            if (!org.recompia.pkp.Storage.hasAllFilesAccess()) null to false
            else runCatching { Players.list() to ProfileStore.exists(Paths.dataRoot) }.getOrDefault(null to false)
        }
        _ui.value = _ui.value.copy(store = store, made = made)
    }

    fun clearError() { _ui.value = _ui.value.copy(error = null) }

    private fun change(what: String, done: () -> Unit = {}, op: () -> ProfileStore.Store) = viewModelScope.launch {
        _ui.value = _ui.value.copy(working = true, error = null)
        val ctx = getApplication<Application>()
        val r = withContext(Dispatchers.IO) { runCatching { Players.change(ctx, what, op) } }
        _ui.value = r.fold(
            { _ui.value.copy(store = it, made = true, working = false) },
            { _ui.value.copy(working = false, error = Players.text(ctx, it)) },
        )
        if (r.isSuccess) done()
    }

    private val scopes get() = Players.scopes(getApplication<Application>())

    fun add(name: String, done: () -> Unit) = change("add", done) { PlayerChanges.add(Paths.dataRoot, scopes, name) }

    fun rename(id: String, name: String, done: () -> Unit) =
        change("rename $id", done) { PlayerChanges.rename(Paths.dataRoot, scopes, id, name) }

    fun remove(id: String) = change("remove $id") { PlayerChanges.remove(Paths.dataRoot, scopes, id) }

    fun select(id: String, done: () -> Unit = {}) = change("select $id", done) { PlayerChanges.select(Paths.dataRoot, scopes, id) }
}
