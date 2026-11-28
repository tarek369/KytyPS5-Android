package com.kytyps5.android.diagnostics

import android.content.Context
import android.content.Intent
import android.net.Uri
import java.io.File
import java.io.IOException
import java.io.RandomAccessFile

/** Shares the emulator's latest log (files/_kyty.txt) through [LogShareProvider]. */
object LogExport {
    const val SOURCE_NAME = "_kyty.txt"
    const val SHARED_DIR = "shared_logs"
    const val SHARED_NAME = "kyty-log.txt"
    const val MAX_SHARED_BYTES = 8L shl 20

    sealed interface Prepared {
        data class Ready(val file: File, val truncated: Boolean) : Prepared
        data class Unavailable(val reason: String) : Prepared
    }

    fun authority(context: Context): String = context.packageName + ".logshare"

    /** Copies the newest [MAX_SHARED_BYTES] of the log into the shared folder (a snapshot, safe while the game runs). */
    fun prepare(filesDir: File): Prepared {
        val source = File(filesDir, SOURCE_NAME)
        if (!source.isFile || source.length() == 0L) {
            return Prepared.Unavailable("There is no game log yet. Start a game once, then export again.")
        }
        val target = File(File(filesDir, SHARED_DIR).apply { mkdirs() }, SHARED_NAME)
        return try {
            val truncated = copyTail(source, target, MAX_SHARED_BYTES)
            Prepared.Ready(target, truncated)
        } catch (e: IOException) {
            Prepared.Unavailable("Could not read the game log: ${e.message}")
        }
    }

    /** Returns true when only the end of [source] was copied. */
    fun copyTail(source: File, target: File, maxBytes: Long): Boolean {
        RandomAccessFile(source, "r").use { input ->
            val start = (input.length() - maxBytes).coerceAtLeast(0)
            input.seek(start)
            target.outputStream().use { out ->
                val buffer = ByteArray(COPY_BUFFER)
                while (true) {
                    val read = input.read(buffer)
                    if (read < 0) break
                    out.write(buffer, 0, read)
                }
            }
            return start > 0
        }
    }

    fun chooser(context: Context, title: String): Intent {
        val uri = Uri.parse("content://${authority(context)}/$SHARED_NAME")
        val send = Intent(Intent.ACTION_SEND).apply {
            type = "text/plain"
            putExtra(Intent.EXTRA_STREAM, uri)
            putExtra(Intent.EXTRA_SUBJECT, "${context.getString(com.kytyps5.android.R.string.app_name)} game log")
            addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION)
        }
        return Intent.createChooser(send, title).addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION)
    }

    private const val COPY_BUFFER = 64 * 1024
}
