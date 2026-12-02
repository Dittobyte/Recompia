// SPDX-License-Identifier: GPL-3.0-or-later
package org.recompia.pkp.profiles

import org.json.JSONObject
import org.recompia.pkp.ui.Ini

/**
 * Whose each settings key is, from the runtime's generated schemas (runtime/docs/controls_schema.json and pkp_ini_schema.json: `scope`
 * per key, `section_scopes` for the sections without key rows; runtime/scripts/gen_settings_doc.ps1), read the way the PC launcher
 * reads them (launcher/src-tauri/src/player_settings.rs), so a key lands in the same file on both and in the game:
 *   controls.ini   a key's scope, else its section's; `player` keys are the player's, `file` ([meta]) is in both, the rest shared
 *   pkp.ini        `[pkp]` keys with scope `player` are the player's; every other key and section stays shared
 */
class PlayerScopes(controlsSchema: String, pkpSchema: String) {
    enum class Scope { PC, PLAYER, FILE }

    /** section -> key -> scope, names as the schema spells them (lower case) */
    private val controlsKeys = keyScopes(controlsSchema)
    private val pkpKeys = keyScopes(pkpSchema)[GAME_SECTION].orEmpty()
    private val sectionScopes: Map<String, Scope> = runCatching {
        val m = JSONObject(controlsSchema).optJSONObject("section_scopes") ?: return@runCatching emptyMap()
        m.keys().asSequence().mapNotNull { k -> scopeOf(m.optString(k))?.let { k to it } }.toMap()
    }.getOrDefault(emptyMap())

    /** The scope of a controls.ini key (null: the section as a whole). Names are compared lower case. */
    fun controls(section: String, key: String?): Scope {
        val s = section.lowercase()
        key?.lowercase()?.let { k -> controlsKeys[s]?.get(k)?.let { return it } }
        return sectionScopes[s] ?: (if (s.startsWith("bindings.")) sectionScopes["bindings.*"] else null) ?: Scope.PC
    }

    /** The scope of a pkp.ini key: only the game's own section has player keys. */
    fun pkp(section: String, key: String): Scope =
        if (section.lowercase() == GAME_SECTION && pkpKeys[key.lowercase()] == Scope.PLAYER) Scope.PLAYER else Scope.PC

    /** The player's part of a controls.ini text: the player's sections and keys, and [meta]. */
    fun controlsPlayerPart(ini: Ini): Ini = ini.filtered { s, k -> s.isNotEmpty() && controls(s, k).let { it == Scope.PLAYER || it == Scope.FILE } }

    /** The shared part of a controls.ini text: everything but the player's sections and keys. */
    fun controlsSharedPart(ini: Ini): Ini = ini.filtered { s, k -> s.isEmpty() || controls(s, k) != Scope.PLAYER }

    /** The player keys of a pkp.ini text. */
    fun pkpPlayerPart(ini: Ini): Ini = ini.filtered { s, k -> k != null && pkp(s, k) == Scope.PLAYER }

    /** pkp.ini without the player keys. */
    fun pkpSharedPart(ini: Ini): Ini = ini.filtered { s, k -> k == null || pkp(s, k) != Scope.PLAYER }

    private companion object {
        /** The game's own section of pkp.ini, the one the generated pkp schema describes. */
        const val GAME_SECTION = "pkp"

        fun scopeOf(word: String): Scope? = when (word) {
            "pc" -> Scope.PC
            "player" -> Scope.PLAYER
            "file" -> Scope.FILE
            else -> null
        }

        fun keyScopes(json: String): Map<String, Map<String, Scope>> = runCatching {
            val sections = JSONObject(json).getJSONArray("sections")
            val out = LinkedHashMap<String, Map<String, Scope>>()
            for (i in 0 until sections.length()) {
                val s = sections.getJSONObject(i)
                val name = s.optString("name")
                if (name in out) continue   // the first section of a name, as player_settings.rs finds it
                val keys = s.optJSONArray("keys") ?: continue
                out[name] = (0 until keys.length()).mapNotNull { j ->
                    val k = keys.getJSONObject(j)
                    scopeOf(k.optString("scope"))?.let { k.optString("key") to it }
                }.distinctBy { it.first }.toMap()
            }
            out
        }.getOrDefault(emptyMap())
    }
}
