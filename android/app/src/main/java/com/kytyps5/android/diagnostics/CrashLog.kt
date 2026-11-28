package com.kytyps5.android.diagnostics

import java.io.ByteArrayOutputStream
import java.util.zip.ZipEntry
import java.util.zip.ZipOutputStream

/** An error the emulator wrote to its log before it exited. */
data class DetectedError(val title: String, val text: String, val exitCode: Int?)

/** One file of a crash bundle. */
class BundlePart(val name: String, val bytes: ByteArray)

/**
 * Pure helpers for crash reports: finding the error in a log, describing the device and the run, and
 * zipping the parts. The collected files and metadata follow CapyPS5 (github.com/Ghael-V/CapyPS5,
 * GPL-2.0), which saves the app log plus its native fatal report; here the bundle also carries the
 * emulator log, the perf log, device and driver info and the launch arguments.
 */
object CrashLog {
    private const val ERROR_MARK = "--- Error ---"
    private const val FATAL_MARK = "--- Fatal Error ---"
    private const val BUILD_MARK = "--- Build ---"
    private val GPU_FATAL = Regex("""GPU fatal: ([^\n]*?), exit (\d+)""")
    private const val MAX_ERROR_CHARS = 1500

    /**
     * The last error block of [log] ("--- Error ---" / "--- Fatal Error ---" with the text after it, up
     * to the next blank line or build header), or the GPU-fatal summary line, or null for a clean log.
     */
    fun detect(log: String): DetectedError? {
        val exit = GPU_FATAL.findAll(log).lastOrNull()?.groupValues?.get(2)?.toIntOrNull()
        val markIndex = maxOf(log.lastIndexOf(ERROR_MARK), log.lastIndexOf(FATAL_MARK))
        if (markIndex < 0) {
            val gpu = GPU_FATAL.findAll(log).lastOrNull() ?: return null
            return DetectedError("GPU error", gpu.groupValues[1], exit)
        }
        val isFatal = log.startsWith(FATAL_MARK, markIndex)
        val markLength = if (isFatal) FATAL_MARK.length else ERROR_MARK.length
        val body = log.substring(markIndex + markLength).trimStart('\n', '\r')
        val end = body.indexOf(BUILD_MARK).let { if (it >= 0) it else body.length }
        val text = body.substring(0, end).trim().take(MAX_ERROR_CHARS)
        if (text.isEmpty()) return null
        return DetectedError(if (isFatal) "Fatal error" else "Error", text, exit)
    }

    fun describeDevice(info: Map<String, String>, driver: String): String = buildString {
        info.forEach { (key, value) -> append(key).append(": ").append(value).append('\n') }
        append("GPU driver: ").append(driver.ifBlank { "system" }).append('\n')
    }

    fun describeRun(run: RunRecord, error: DetectedError?): String = buildString {
        append("Game: ").append(run.title).append('\n')
        append("Path: ").append(run.gamePath).append('\n')
        append("Started: ").append(run.startedMs).append(" (epoch ms)\n")
        error?.let {
            append("Error: ").append(it.title).append(if (it.exitCode != null) " (exit ${it.exitCode})" else "").append('\n')
            append(it.text).append('\n')
        }
        append("\nLaunch arguments:\n")
        run.args.forEach { append("  ").append(it).append('\n') }
        append("\nEnvironment:\n")
        run.env.forEach { append("  ").append(it).append('\n') }
    }

    /** File name of a saved bundle, e.g. kytyps5-crash-20260101-120000.zip. */
    fun bundleName(stamp: String): String = "kytyps5-crash-$stamp.zip"

    fun zip(parts: List<BundlePart>): ByteArray {
        val bytes = ByteArrayOutputStream()
        ZipOutputStream(bytes).use { zip ->
            parts.forEach { part ->
                zip.putNextEntry(ZipEntry(part.name))
                zip.write(part.bytes)
                zip.closeEntry()
            }
        }
        return bytes.toByteArray()
    }
}
