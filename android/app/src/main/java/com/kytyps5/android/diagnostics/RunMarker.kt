package com.kytyps5.android.diagnostics

import java.io.File
import java.io.IOException
import org.json.JSONArray
import org.json.JSONException
import org.json.JSONObject

/** What the launcher knew when it started a game; kept so a crash report can describe the run. */
data class RunRecord(
    val gamePath: String,
    val title: String,
    val startedMs: Long,
    /** Size of files/_kyty.txt at launch; only text after it belongs to this run (the file may be truncated). */
    val logOffset: Long,
    val args: List<String>,
    val env: List<String>,
    val driver: String,
    val cleanExit: Boolean = false,
)

/**
 * Marker of the last game run. The emulator ends the whole process with _Exit() on fatal errors, so
 * Java never learns the exit status; instead the launcher writes this before a run, the pause menu
 * marks a deliberate quit, and the next launcher start inspects the run's slice of the log.
 * CapyPS5 (github.com/Ghael-V/CapyPS5, GPL-2.0) uses a last_error.txt left by its native side for the
 * same purpose.
 */
class RunMarker(filesDir: File) {
    private val file = File(filesDir, FILE_NAME)

    fun read(): RunRecord? {
        if (!file.isFile) return null
        return try {
            val json = JSONObject(file.readText())
            RunRecord(
                gamePath = json.getString(KEY_GAME),
                title = json.optString(KEY_TITLE),
                startedMs = json.optLong(KEY_STARTED),
                logOffset = json.optLong(KEY_OFFSET),
                args = json.optJSONArray(KEY_ARGS).toList(),
                env = json.optJSONArray(KEY_ENV).toList(),
                driver = json.optString(KEY_DRIVER),
                cleanExit = json.optBoolean(KEY_CLEAN),
            )
        } catch (e: JSONException) {
            null
        } catch (e: IOException) {
            null
        }
    }

    fun begin(record: RunRecord) = write(record.copy(cleanExit = false))

    fun markCleanExit() {
        read()?.let { write(it.copy(cleanExit = true)) }
    }

    fun clear() {
        if (file.exists() && !file.delete()) file.writeText("")
    }

    private fun write(record: RunRecord) {
        val json = JSONObject()
            .put(KEY_GAME, record.gamePath).put(KEY_TITLE, record.title)
            .put(KEY_STARTED, record.startedMs).put(KEY_OFFSET, record.logOffset)
            .put(KEY_ARGS, JSONArray(record.args)).put(KEY_ENV, JSONArray(record.env))
            .put(KEY_DRIVER, record.driver).put(KEY_CLEAN, record.cleanExit)
        val temp = File(file.parentFile, "$FILE_NAME.tmp")
        temp.writeText(json.toString())
        if (!temp.renameTo(file)) throw IOException("cannot write ${file.path}")
    }

    private fun JSONArray?.toList(): List<String> = if (this == null) emptyList() else (0 until length()).map { optString(it) }

    companion object {
        const val FILE_NAME = "last_run.json"
        private const val KEY_GAME = "game"
        private const val KEY_TITLE = "title"
        private const val KEY_STARTED = "started"
        private const val KEY_OFFSET = "logOffset"
        private const val KEY_ARGS = "args"
        private const val KEY_ENV = "env"
        private const val KEY_DRIVER = "driver"
        private const val KEY_CLEAN = "clean"
    }
}
