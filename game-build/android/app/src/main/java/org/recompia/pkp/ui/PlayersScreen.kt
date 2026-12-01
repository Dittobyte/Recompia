// SPDX-License-Identifier: GPL-3.0-or-later
package org.recompia.pkp.ui

import androidx.activity.compose.BackHandler
import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.FlowRow
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.WindowInsets
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.safeDrawing
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.layout.windowInsetsPadding
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.verticalScroll
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.rounded.Add
import androidx.compose.material.icons.rounded.Edit
import androidx.compose.material.icons.rounded.PersonRemove
import androidx.compose.material.icons.rounded.PlayArrow
import androidx.compose.material.icons.rounded.Warning
import androidx.compose.material3.AlertDialog
import androidx.compose.material3.Icon
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedTextField
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import org.recompia.pkp.R
import org.recompia.pkp.profiles.ProfileStore

/** "Who's playing?" at app start with two players or more (PROFILES-PLAN 3.7): a tile per player, the active one focused; B keeps them. */
@Composable
fun WhoIsPlayingScreen(vm: PlayersViewModel, onDone: () -> Unit) {
    val ui by vm.ui.collectAsStateWithLifecycle()
    var adding by remember { mutableStateOf(false) }
    BackHandler(onBack = onDone)
    ArtBackground(sharp = true) {
        Column(
            Modifier.fillMaxSize().windowInsetsPadding(WindowInsets.safeDrawing).verticalScroll(rememberScrollState()).padding(24.dp),
            verticalArrangement = Arrangement.spacedBy(24.dp, Alignment.CenterVertically),
            horizontalAlignment = Alignment.CenterHorizontally,
        ) {
            Heading(stringResource(R.string.ui_players_who), big = true)
            FlowRow(horizontalArrangement = Arrangement.spacedBy(16.dp, Alignment.CenterHorizontally), verticalArrangement = Arrangement.spacedBy(16.dp)) {
                ui.store?.profiles?.forEach { p ->
                    val active = p.id == ui.active?.id
                    PlayerTile(p.name, active, if (active) Modifier.initialFocus() else Modifier) {
                        if (active) onDone() else vm.select(p.id, onDone)
                    }
                }
                AddTile { vm.clearError(); adding = true }
            }
            ui.error?.let { Banner(it, Rc.warn, Rc.tintWarn, Icons.Rounded.Warning) }
        }
    }
    if (adding) NameDialog(stringResource(R.string.ui_players_add), "", ui.working, ui.error, { vm.add(it) { adding = false } }, { adding = false })
}

/** The players page: who plays now, switch, add, rename, remove. */
@Composable
fun PlayersScreen(vm: PlayersViewModel, onBack: () -> Unit) {
    val ui by vm.ui.collectAsStateWithLifecycle()
    var adding by remember { mutableStateOf(false) }
    var renaming by remember { mutableStateOf<ProfileStore.Profile?>(null) }
    var removing by remember { mutableStateOf<ProfileStore.Profile?>(null) }
    Page(stringResource(R.string.ui_players), onBack) {
        GlassCard(Modifier.fillMaxWidth(), padding = 12.dp) {
            Body(stringResource(R.string.ui_players_intro), modifier = Modifier.padding(horizontal = 12.dp))
            if (!ui.made) Body(stringResource(R.string.ui_players_first_note), Rc.text3, Modifier.padding(horizontal = 12.dp))
            ui.error?.let { Banner(it, Rc.warn, Rc.tintWarn, Icons.Rounded.Warning) }
            ui.store?.profiles?.forEach { p ->
                val active = p.id == ui.active?.id
                PlayerRow(p, active, ui.made, ui.working,
                    onPlay = { vm.select(p.id) }, onRename = { vm.clearError(); renaming = p }, onRemove = { removing = p })
            }
            RcButton(stringResource(R.string.ui_players_add), { vm.clearError(); adding = true }, Modifier.padding(horizontal = 12.dp),
                icon = Icons.Rounded.Add, kind = Kind.PRIMARY, enabled = !ui.working && ui.store != null)
        }
    }
    if (adding) NameDialog(stringResource(R.string.ui_players_add), "", ui.working, ui.error, { vm.add(it) { adding = false } }, { adding = false })
    renaming?.let { p ->
        NameDialog(stringResource(R.string.ui_players_rename), p.name, ui.working, ui.error, { vm.rename(p.id, it) { renaming = null } }, { renaming = null })
    }
    removing?.let { p ->
        Confirm(stringResource(R.string.ui_players_remove_title, p.name), stringResource(R.string.ui_players_remove_body, p.name),
            stringResource(R.string.ui_players_remove), { vm.remove(p.id) }, { removing = null })
    }
}

@Composable
private fun PlayerRow(p: ProfileStore.Profile, active: Boolean, made: Boolean, working: Boolean,
                      onPlay: () -> Unit, onRename: () -> Unit, onRemove: () -> Unit) {
    Column(Modifier.fillMaxWidth().padding(horizontal = 12.dp, vertical = 4.dp), verticalArrangement = Arrangement.spacedBy(8.dp)) {
        Row(verticalAlignment = Alignment.CenterVertically) {
            Initial(p.name, active, 40)
            Text(p.name, style = MaterialTheme.typography.titleMedium, color = Rc.text, maxLines = 1, overflow = TextOverflow.Ellipsis,
                modifier = Modifier.padding(start = 14.dp).weight(1f))
            if (active && made) Pill(stringResource(R.string.ui_players_playing), Rc.accent, Rc.tintAccent)
        }
        FlowRow(horizontalArrangement = Arrangement.spacedBy(8.dp), verticalArrangement = Arrangement.spacedBy(8.dp)) {
            if (!active) RcButton(stringResource(R.string.ui_players_play_as), onPlay, icon = Icons.Rounded.PlayArrow, enabled = !working)
            // renaming the only player of a folder without profiles would make profiles.json: adding a player does that
            if (made) RcButton(stringResource(R.string.ui_players_rename), onRename, icon = Icons.Rounded.Edit, enabled = !working)
            if (made && p.id != ProfileStore.DEFAULT_ID)
                RcButton(stringResource(R.string.ui_players_remove), onRemove, icon = Icons.Rounded.PersonRemove, kind = Kind.QUIET, enabled = !working)
        }
    }
}

@Composable
private fun Initial(name: String, active: Boolean, sizeDp: Int) {
    val first = name.trim().let { if (it.isEmpty()) "?" else it.substring(0, it.offsetByCodePoints(0, 1)).uppercase() }
    Box(Modifier.size(sizeDp.dp).clip(CircleShape).background(if (active) Rc.accent else Rc.surface2), contentAlignment = Alignment.Center) {
        Text(first, style = if (sizeDp > 48) MaterialTheme.typography.headlineMedium else MaterialTheme.typography.titleMedium,
            color = if (active) Rc.onAccent else Rc.text)
    }
}

@Composable
private fun PlayerTile(name: String, active: Boolean, modifier: Modifier = Modifier, onClick: () -> Unit) {
    val shape = RoundedCornerShape(Rc.radiusLg)
    Column(
        modifier.width(152.dp).clip(shape).background(if (active) Rc.glass else Rc.glassLight).focusRing(shape)
            .clickable(role = Role.Button, onClick = onClick).padding(16.dp),
        horizontalAlignment = Alignment.CenterHorizontally, verticalArrangement = Arrangement.spacedBy(12.dp),
    ) {
        Initial(name, active, 72)
        Text(name, style = MaterialTheme.typography.titleMedium, color = Rc.text, maxLines = 2, overflow = TextOverflow.Ellipsis, textAlign = TextAlign.Center)
    }
}

@Composable
private fun AddTile(onClick: () -> Unit) {
    val shape = RoundedCornerShape(Rc.radiusLg)
    Column(
        Modifier.width(152.dp).clip(shape).background(Rc.glassLight).focusRing(shape).clickable(role = Role.Button, onClick = onClick).padding(16.dp),
        horizontalAlignment = Alignment.CenterHorizontally, verticalArrangement = Arrangement.spacedBy(12.dp),
    ) {
        Box(Modifier.size(72.dp).clip(CircleShape).background(Rc.surface2), contentAlignment = Alignment.Center) {
            Icon(Icons.Rounded.Add, null, tint = Rc.accent, modifier = Modifier.size(36.dp))
        }
        Text(stringResource(R.string.ui_players_add), style = MaterialTheme.typography.titleMedium, color = Rc.text, textAlign = TextAlign.Center)
    }
}

/** A player's name: add or rename. [error] is the last refusal (a taken name), shown under the field. */
@Composable
private fun NameDialog(title: String, initial: String, working: Boolean, error: String?, onSave: (String) -> Unit, onDismiss: () -> Unit) {
    var name by remember { mutableStateOf(initial) }
    AlertDialog(
        onDismissRequest = onDismiss,
        containerColor = Rc.solidRaised,
        title = { Text(title, style = MaterialTheme.typography.headlineSmall) },
        text = {
            Column(verticalArrangement = Arrangement.spacedBy(8.dp)) {
                OutlinedTextField(name, { name = it }, label = { Text(stringResource(R.string.ui_players_name)) }, singleLine = true,
                    isError = error != null, modifier = Modifier.fillMaxWidth().initialFocus())
                if (error != null) Text(error, style = MaterialTheme.typography.bodySmall, color = Rc.warn)
            }
        },
        confirmButton = { RcButton(stringResource(R.string.ui_players_save), { onSave(name) }, kind = Kind.PRIMARY, enabled = !working && name.isNotBlank()) },
        dismissButton = { RcButton(stringResource(R.string.ui_cancel), onDismiss) },
    )
}
