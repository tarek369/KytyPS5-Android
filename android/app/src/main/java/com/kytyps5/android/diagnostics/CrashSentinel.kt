package com.kytyps5.android.diagnostics

import java.io.File
import java.io.IOException
import org.json.JSONException
import org.json.JSONObject

/** A custom-driver launch that has started but not yet reached working graphics. */
data class SentinelState(val driverId: String, val attempts: Int, val gamePath: String)

/**
 * Crash marker for custom GPU drivers. It is written before the emulator boots and deleted once
 * graphics are up, so a file that is still there when the launcher starts means the last launch
 * died during startup. [attempts] counts consecutive failed launches with the same driver.
 */
class CrashSentinel(filesDir: File) {
    private val file = File(filesDir, FILE_NAME)

    fun read(): SentinelState? {
        if (!file.isFile) return null
        return try {
            val json = JSONObject(file.readText())
            val id = json.optString(KEY_DRIVER)
            if (id.isEmpty()) null else SentinelState(id, json.optInt(KEY_ATTEMPTS, 1), json.optString(KEY_GAME))
        } catch (e: JSONException) {
            null
        } catch (e: IOException) {
            null
        }
    }

    /** Records a launch with [driverId]; the count continues only if the previous launch used the same driver. */
    fun arm(driverId: String, gamePath: String): SentinelState {
        val previous = read()
        val attempts = if (previous?.driverId == driverId) previous.attempts + 1 else 1
        val state = SentinelState(driverId, attempts, gamePath)
        write(state)
        return state
    }

    fun clear() {
        if (file.exists() && !file.delete()) file.writeText("")
    }

    private fun write(state: SentinelState) {
        val json = JSONObject().put(KEY_DRIVER, state.driverId).put(KEY_ATTEMPTS, state.attempts).put(KEY_GAME, state.gamePath)
        val temp = File(file.parentFile, "$FILE_NAME.tmp")
        temp.writeText(json.toString())
        if (!temp.renameTo(file)) throw IOException("cannot write ${file.path}")
    }

    companion object {
        const val FILE_NAME = "gpu_driver_launch.sentinel"
        /** Consecutive failed launches with one driver before the launcher drops it. */
        const val MAX_FAILED_LAUNCHES = 2
        private const val KEY_DRIVER = "driver"
        private const val KEY_ATTEMPTS = "attempts"
        private const val KEY_GAME = "game"

        fun shouldRevert(state: SentinelState?): Boolean = state != null && state.attempts >= MAX_FAILED_LAUNCHES
    }
}
