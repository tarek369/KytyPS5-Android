package com.kytyps5.android.diagnostics

import java.io.File
import java.io.IOException

/**
 * Runtime knobs through the emulator's live-knob file: with KYTY_LIVE_KNOBS=1 the renderer re-reads
 * files/_live.txt once a second (src/graphics/host_gpu/renderer/liveKnobs.h), so a value written here
 * takes effect without restarting the game. Lines are `key=value`; keys this class does not manage
 * (skip=, marks=, pad= ...) are left untouched.
 */
object LiveKnobs {
    const val FILE_NAME = "_live.txt"
    const val ENV = "KYTY_LIVE_KNOBS"

    /** Frame generation on/off at run time (experimental backend). */
    const val KEY_FRAMEGEN = "framegen"

    /** GPU submit pipeline on/off (overrides KYTY_GPU_PIPELINE). */
    const val KEY_GPU_PIPE = "gpu_pipe"

    /** Keys the launcher manages: reset at every game start so an old session cannot leak into the next. */
    val MANAGED_KEYS = listOf(KEY_FRAMEGEN, KEY_GPU_PIPE)

    /** [text] with `key=value` set; a null [value] removes the key. Other lines keep their order. */
    fun set(text: String, key: String, value: Int?): String {
        val lines = text.lines().filter { it.isNotBlank() }.filterNot { it.substringBefore('=').trim() == key }
        val updated = if (value == null) lines else lines + "$key=$value"
        return if (updated.isEmpty()) "" else updated.joinToString("\n", postfix = "\n")
    }

    fun get(text: String, key: String): Int? =
        text.lines().lastOrNull { it.substringBefore('=').trim() == key && it.contains('=') }
            ?.substringAfter('=')?.trim()?.toIntOrNull()
}

/** The live-knob file in the app's files directory (the emulator's working directory). */
class LiveKnobsFile(filesDir: File) {
    private val file = File(filesDir, LiveKnobs.FILE_NAME)

    fun read(key: String): Int? = LiveKnobs.get(readText(), key)

    /** Writes the knob; false when the file cannot be written. */
    fun write(key: String, value: Int?): Boolean = try {
        file.writeText(LiveKnobs.set(readText(), key, value))
        true
    } catch (e: IOException) {
        false
    }

    /** Removes every knob the launcher manages. */
    fun clearManaged() {
        LiveKnobs.MANAGED_KEYS.forEach { write(it, null) }
    }

    private fun readText(): String = try {
        if (file.isFile) file.readText() else ""
    } catch (e: IOException) {
        ""
    }
}
