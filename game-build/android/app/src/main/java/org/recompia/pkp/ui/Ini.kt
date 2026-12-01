// SPDX-License-Identifier: GPL-3.0-or-later
package org.recompia.pkp.ui

import java.io.File

/**
 * A careful line editor for the runtime's ini files (pkp.ini, controls.ini), the same rules as the launcher's
 * launcher/src-tauri/src/ini.rs: lines are kept as they are, `set` changes only the value text of one `key = value` line
 * (keeping key spelling, spacing and a trailing comment) or inserts a new line. Comments, blank lines, unknown keys and the
 * line-ending style survive. Section and key names are case-insensitive, as in the runtime.
 */
class Ini private constructor(private val lines: MutableList<String>, private val eol: String, private val finalEol: Boolean) {

    /** Loaded from a file that exists but could not be read: [save] never writes it back (it would replace the file with this
     *  near-empty ini: pkp.ini lost its [fs] paths that way, and the build failed). */
    var unreadable = false
        private set

    private fun find(section: String, key: String): Int? {
        val s = section.lowercase()
        val k = key.lowercase()
        var cur = ""
        var hit: Int? = null
        lines.forEachIndexed { i, line ->
            val name = sectionName(line)
            if (name != null) cur = name
            else if (cur == s) {
                val eq = keyEq(line)
                if (eq != null && line.substring(0, eq).trim().lowercase() == k) hit = i
            }
        }
        return hit
    }

    fun get(section: String, key: String): String? {
        val i = find(section, key) ?: return null
        val line = lines[i]
        val eq = keyEq(line) ?: return null
        return unquote(splitValue(line.substring(eq + 1).trimStart()).first)
    }

    fun set(section: String, key: String, value: String) {
        val v = formatValue(value)
        val i = find(section, key)
        if (i != null) {
            val line = lines[i]
            val eq = keyEq(line)!!
            val after = line.substring(eq + 1)
            val blanks = after.length - after.trimStart().length
            val tail = splitValue(after.substring(blanks)).second
            lines[i] = line.substring(0, eq + 1) + after.substring(0, blanks) + v + tail
            return
        }
        val newLine = "$key = $v"
        val target = section.lowercase()
        var cur = ""
        var last: Int? = null
        lines.forEachIndexed { idx, line ->
            val name = sectionName(line)
            if (name != null) {
                cur = name
                if (cur == target) last = idx
            } else if (cur == target && line.isNotBlank()) last = idx
        }
        val at = last
        if (at != null) lines.add(at + 1, newLine)
        else {
            if (lines.isNotEmpty() && lines.last().isNotBlank()) lines.add("")
            lines.add("[$section]")
            lines.add(newLine)
        }
    }

    /** Removes the key's line (the last one, as [get] reads it); nothing else changes. */
    fun remove(section: String, key: String) {
        find(section, key)?.let { lines.removeAt(it) }
    }

    /** Removes every line of the key (a repeated key too). Returns whether one was there (ini.rs remove). */
    fun removeEvery(section: String, key: String): Boolean {
        var removed = false
        while (true) {
            val i = find(section, key) ?: return removed
            lines.removeAt(i)
            removed = true
        }
    }

    /** Every `section.key` (lower case) with its value, in file order; a repeated key keeps the last value (ini.rs all). */
    fun all(): List<Pair<String, String>> {
        var cur = ""
        val out = LinkedHashMap<String, String>()
        for (line in lines) {
            val name = sectionName(line)
            if (name != null) { cur = name; continue }
            val eq = keyEq(line) ?: continue
            if (cur.isEmpty()) continue
            out["$cur.${line.substring(0, eq).trim().lowercase()}"] = unquote(splitValue(line.substring(eq + 1).trimStart()).first)
        }
        return out.toList()
    }

    /**
     * The lines [keep] takes, as an ini of their own (same line endings; ini.rs filtered). `keep(section, key)` decides each
     * `key = value` line (names lower case); `keep(section, null)` the section's other lines (header, comments, blanks, lines that are
     * no key), which also go with it when it keeps any key. Lines before the first section are section "".
     */
    fun filtered(keep: (String, String?) -> Boolean): Ini {
        val out = mutableListOf<String>()
        val block = mutableListOf<String>()
        var cur = ""
        var whole = keep("", null)
        var any = false
        fun flush() { if (whole || any) out.addAll(block); block.clear() }
        for (line in lines) {
            val name = sectionName(line)
            if (name != null) {
                flush()
                cur = name; whole = keep(cur, null); any = false
                block.add(line)
                continue
            }
            val eq = keyEq(line)
            if (eq == null) block.add(line)
            else if (keep(cur, line.substring(0, eq).trim().lowercase())) { block.add(line); any = true }
        }
        flush()
        return Ini(out, eol, finalEol || lines.isEmpty())
    }

    /** This ini with [other]'s lines after its own, a blank line between (ini.rs joined). */
    fun joined(other: Ini): Ini {
        val out = lines.toMutableList()
        if (other.lines.isNotEmpty()) {
            if (out.isNotEmpty() && out.last().isNotBlank()) out.add("")
            out.addAll(other.lines)
        }
        return Ini(out, eol, finalEol)
    }

    fun isEmpty(): Boolean = lines.all { it.isBlank() }

    fun text(): String = lines.joinToString(eol) + if (finalEol && lines.isNotEmpty()) eol else ""

    /** Written in one step ([org.recompia.pkp.FileWrite.atomic]). Not for an ini loaded from a file that could not be read ([unreadable]). */
    fun save(file: File) {
        if (unreadable) {
            android.util.Log.w(org.recompia.pkp.Paths.TAG, "${file.name} could not be read when it was loaded: it is not written back")
            return
        }
        org.recompia.pkp.FileWrite.atomic(file, text())
    }

    companion object {
        /** Held by every load-modify-save of the game folder's ini files in the app process (settings, phone defaults, the dump paths,
         *  the GPU driver, the players' switch), so no edit is lost to another one that read the file before it was saved. */
        val FILES_LOCK = Any()

        /** An empty ini that [save] writes (a file to be made). */
        fun empty(): Ini = Ini(mutableListOf(), "\n", true)

        /** Throws if the editor loses a line it must keep. The debug fake builder runs it before every fake build. */
        fun selfCheck() {
            val i = parse("; c\r\n[Display]\r\nVsync = 1 ; keep\r\nunknown=x\r\n")
            i.set("display", "vsync", "0"); i.set("display", "fps_limit", "60"); i.set("pkp", "camera_aim", "1")
            check(i.text() == "; c\r\n[Display]\r\nVsync = 0 ; keep\r\nunknown=x\r\nfps_limit = 60\r\n\r\n[pkp]\r\ncamera_aim = 1\r\n") { i.text() }
            check(parse(i.text()).get("DISPLAY", "VSYNC") == "0")
        }

        fun parse(text: String): Ini {
            val eol = if (text.contains("\r\n")) "\r\n" else "\n"
            return Ini(text.lines().let { if (text.endsWith("\n")) it.dropLast(1) else it }
                .map { it.removeSuffix("\r") }.toMutableList(), eol, text.endsWith("\n"))
        }

        /** A missing file is an empty ini (the runtime then uses its defaults), and so is a file of 0 bytes. One that exists and cannot be
         *  read, or reads nothing although it has bytes, is an empty ini marked [unreadable], which [save] refuses to write back. */
        fun load(file: File): Ini {
            if (!file.exists()) return Ini(mutableListOf(), "\n", true)
            val text = runCatching { file.readText() }.getOrNull()
            if (text == null || (text.isEmpty() && file.length() > 0)) return Ini(mutableListOf(), "\n", true).also { it.unreadable = true }
            return parse(text)
        }

        /** [load] for an edit that is saved back: null for a file that could not be read. */
        fun loadForEdit(file: File): Ini? = load(file).takeUnless { it.unreadable }

        private fun sectionName(line: String): String? {
            val t = line.trim()
            if (!t.startsWith("[")) return null
            val end = t.indexOf(']')
            return if (end > 0) t.substring(1, end).trim().lowercase() else null
        }

        private fun keyEq(line: String): Int? {
            val t = line.trimStart()
            if (t.isEmpty() || t[0] == ';' || t[0] == '#' || t[0] == '[') return null
            return line.indexOf('=').takeIf { it >= 0 }
        }

        private fun splitValue(rest: String): Pair<String, String> {
            if (rest.startsWith("\"")) {
                val close = rest.indexOf('"', 1)
                if (close > 0) return rest.substring(0, close + 1) to rest.substring(close + 1)
            }
            for (i in 1 until rest.length) {
                if ((rest[i] == ';' || rest[i] == '#') && (rest[i - 1] == ' ' || rest[i - 1] == '\t')) {
                    var s = i
                    while (s > 0 && (rest[s - 1] == ' ' || rest[s - 1] == '\t')) s--
                    return rest.substring(0, s) to rest.substring(s)
                }
            }
            val trimmed = rest.trimEnd()
            return trimmed to rest.substring(trimmed.length)
        }

        private fun unquote(v: String): String {
            val t = v.trim()
            return if (t.length >= 2 && t.startsWith("\"") && t.endsWith("\"")) t.substring(1, t.length - 1) else t
        }

        private fun formatValue(value: String): String {
            val v = value.filter { it != '\r' && it != '\n' }
            val needs = v != v.trim() || v.contains(" ;") || v.contains(" #") || v.contains("\t;") || v.contains("\t#") || v.startsWith("\"")
            return if (needs && !v.contains('"')) "\"$v\"" else v
        }
    }
}
