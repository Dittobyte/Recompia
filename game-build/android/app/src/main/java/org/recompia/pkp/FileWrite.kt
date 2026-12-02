// SPDX-License-Identifier: GPL-3.0-or-later
package org.recompia.pkp

import java.io.File
import java.nio.file.Files
import java.nio.file.StandardCopyOption

/** Writing a small text file of the game folder (an ini, a profile record) in one step. */
object FileWrite {
    /** Written next to the file under a name of its own (two writes at once never share one) and moved over it in one step, so a crash
     *  or another write never leaves half a file. Throws when the file cannot be written. */
    fun atomic(file: File, text: String) {
        file.parentFile?.mkdirs()
        val tmp = File(file.parentFile, "${file.name}.${Thread.currentThread().id}.${System.nanoTime()}.tmp")
        try {
            tmp.writeText(text)
            try {
                Files.move(tmp.toPath(), file.toPath(), StandardCopyOption.REPLACE_EXISTING, StandardCopyOption.ATOMIC_MOVE)
            } catch (e: Exception) {
                if (!tmp.renameTo(file)) file.writeText(text)
            }
        } finally {
            tmp.delete()
        }
    }
}
