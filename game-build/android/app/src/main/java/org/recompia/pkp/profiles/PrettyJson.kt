// SPDX-License-Identifier: GPL-3.0-or-later
package org.recompia.pkp.profiles

import org.json.JSONArray
import org.json.JSONObject

/**
 * JSON text in the layout the PC launcher writes its profile files in (serde_json::to_string_pretty): two-space indent, `"key": value`,
 * `{}` / `[]` when empty, no newline at the end. Objects keep their key order (insertion order on Android), so a file the PC wrote and
 * this app rewrites keeps its shape. What comes in: [Obj] (this app's own files, fields in the PC's order), and what org.json reads:
 * objects, arrays, strings, numbers, booleans, null.
 */
internal object PrettyJson {
    /** An object whose fields are written in this order (the PC's struct order). */
    class Obj(vararg val fields: Pair<String, Any?>)

    fun write(v: Any?): String = StringBuilder().also { value(it, v, "") }.toString()

    private fun obj(out: StringBuilder, fields: List<Pair<String, Any?>>, indent: String) {
        if (fields.isEmpty()) { out.append("{}"); return }
        val inner = "$indent  "
        out.append("{\n")
        fields.forEachIndexed { i, (k, v) ->
            out.append(inner); string(out, k); out.append(": "); value(out, v, inner)
            out.append(if (i < fields.lastIndex) ",\n" else "\n")
        }
        out.append(indent).append('}')
    }

    private fun value(out: StringBuilder, v: Any?, indent: String) {
        when (v) {
            null, JSONObject.NULL -> out.append("null")
            is String -> string(out, v)
            is Boolean, is Int, is Long -> out.append(v.toString())
            is Number -> out.append(JSONObject.numberToString(v))
            is Obj -> obj(out, v.fields.toList(), indent)
            is JSONObject -> obj(out, v.keys().asSequence().map { it to v.opt(it) }.toList(), indent)
            is List<*> -> array(out, v, indent)
            is JSONArray -> array(out, (0 until v.length()).map { v.opt(it) }, indent)
            else -> string(out, v.toString())
        }
    }

    private fun array(out: StringBuilder, items: List<*>, indent: String) {
        if (items.isEmpty()) { out.append("[]"); return }
        val inner = "$indent  "
        out.append("[\n")
        items.forEachIndexed { i, item ->
            out.append(inner); value(out, item, inner)
            out.append(if (i < items.lastIndex) ",\n" else "\n")
        }
        out.append(indent).append(']')
    }

    /** serde_json's escaping: the quote, the backslash and control characters; everything else as it is (UTF-8 on disk). */
    private fun string(out: StringBuilder, s: String) {
        out.append('"')
        for (c in s) {
            when (c) {
                '"' -> out.append("\\\"")
                '\\' -> out.append("\\\\")
                '\n' -> out.append("\\n")
                '\r' -> out.append("\\r")
                '\t' -> out.append("\\t")
                '\b' -> out.append("\\b")
                '\u000c' -> out.append("\\f")
                else -> if (c < ' ') out.append("\\u%04x".format(c.code)) else out.append(c)
            }
        }
        out.append('"')
    }
}
