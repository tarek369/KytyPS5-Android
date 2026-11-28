package com.kytyps5.android.diagnostics

import android.content.ContentValues
import android.content.Context
import android.content.Intent
import android.net.Uri
import android.os.Build
import android.os.Environment
import android.provider.MediaStore
import java.io.File
import java.io.IOException
import java.io.RandomAccessFile
import java.text.SimpleDateFormat
import java.util.Date
import java.util.Locale

/** Result of looking at the last run: the error to show, with the run it belongs to. */
data class CrashFinding(val run: RunRecord, val error: DetectedError)

/**
 * Reads the log of the last run, builds the crash bundle (zip) and saves it to Downloads or shares it.
 * Bundle: _kyty.txt (tail), _perf_log.txt (tail), logcat.txt (this app, best effort), device.txt,
 * run.txt (game, error, launch arguments and environment).
 */
class CrashReports(private val context: Context) {
    private val filesDir: File = context.filesDir
    private val marker = RunMarker(filesDir)

    /** The unreported error of the last run, or null. Call [dismiss] once it was shown. */
    fun findCrash(): CrashFinding? {
        val run = marker.read() ?: return null
        if (run.cleanExit) return null
        val file = File(filesDir, LogExport.SOURCE_NAME)
        // A log shorter than at launch was truncated by a newer run: read it from the start.
        val offset = if (run.logOffset <= file.length()) run.logOffset else 0L
        val error = CrashLog.detect(readTail(file, MAX_LOG_BYTES, offset)) ?: return null
        return CrashFinding(run, error)
    }

    fun dismiss() = marker.clear()

    /** The current run as a finding without an error, for a manual "Save log" from the pause menu. */
    fun currentRun(): CrashFinding? = marker.read()?.let { run ->
        CrashFinding(run, DetectedError("Manual log save", "No error was recorded; the log was saved on request.", null))
    }

    fun saveToDownloads(finding: CrashFinding): Result<String> = runCatching {
        val bytes = CrashLog.zip(parts(finding))
        val name = CrashLog.bundleName(SimpleDateFormat("yyyyMMdd-HHmmss", Locale.US).format(Date()))
        val values = ContentValues().apply {
            put(MediaStore.Downloads.DISPLAY_NAME, name)
            put(MediaStore.Downloads.MIME_TYPE, "application/zip")
            put(MediaStore.Downloads.RELATIVE_PATH, Environment.DIRECTORY_DOWNLOADS + "/KytyPS5")
        }
        val uri = context.contentResolver.insert(MediaStore.Downloads.EXTERNAL_CONTENT_URI, values)
            ?: throw IOException("Downloads is not writable")
        context.contentResolver.openOutputStream(uri)?.use { it.write(bytes) } ?: throw IOException("cannot open $uri")
        "Download/KytyPS5/$name"
    }

    /** Writes the bundle into shared_logs and returns a share-sheet intent for it. */
    fun shareIntent(finding: CrashFinding): Result<Intent> = runCatching {
        val dir = File(filesDir, LogExport.SHARED_DIR).apply { mkdirs() }
        val target = File(dir, SHARE_NAME)
        target.writeBytes(CrashLog.zip(parts(finding)))
        val uri = Uri.parse("content://${LogExport.authority(context)}/$SHARE_NAME")
        val send = Intent(Intent.ACTION_SEND).apply {
            type = "application/zip"
            putExtra(Intent.EXTRA_STREAM, uri)
            putExtra(Intent.EXTRA_SUBJECT, "${context.getString(com.kytyps5.android.R.string.app_name)} crash report")
            addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION)
        }
        Intent.createChooser(send, "Share crash report").addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION)
    }

    private fun parts(finding: CrashFinding): List<BundlePart> = listOfNotNull(
        BundlePart("run.txt", CrashLog.describeRun(finding.run, finding.error).toByteArray()),
        BundlePart("device.txt", CrashLog.describeDevice(deviceInfo(), finding.run.driver).toByteArray()),
        tail(LogExport.SOURCE_NAME, MAX_LOG_BYTES),
        tail(PERF_LOG, MAX_PERF_BYTES),
        logcat(),
    )

    private fun tail(name: String, maxBytes: Long): BundlePart? {
        val file = File(filesDir, name)
        if (!file.isFile) return null
        return BundlePart(name, readTail(file, maxBytes).toByteArray())
    }

    private fun logcat(): BundlePart? = try {
        val process = Runtime.getRuntime().exec(arrayOf("logcat", "-d", "-t", LOGCAT_LINES.toString(), "-v", "time"))
        val text = process.inputStream.use { it.readBytes() }
        process.waitFor()
        BundlePart("logcat.txt", text)
    } catch (e: IOException) {
        null
    }

    private fun deviceInfo(): Map<String, String> = linkedMapOf(
        "Device" to "${Build.MANUFACTURER} ${Build.MODEL}",
        "SoC" to "${Build.SOC_MANUFACTURER} ${Build.SOC_MODEL}",
        "Android" to "${Build.VERSION.RELEASE} (API ${Build.VERSION.SDK_INT})",
        "ABI" to Build.SUPPORTED_ABIS.joinToString(),
        "App version" to runCatching {
            context.packageManager.getPackageInfo(context.packageName, 0).versionName.orEmpty()
        }.getOrDefault("unknown"),
    )

    private fun readTail(file: File, maxBytes: Long, minStart: Long = 0): String {
        if (!file.isFile) return ""
        return try {
            RandomAccessFile(file, "r").use { input ->
                val start = maxOf(input.length() - maxBytes, minStart, 0L)
                input.seek(start)
                val buffer = ByteArray((input.length() - start).toInt())
                input.readFully(buffer)
                String(buffer, Charsets.UTF_8)
            }
        } catch (e: IOException) {
            ""
        }
    }

    private companion object {
        const val MAX_LOG_BYTES = 8L shl 20
        const val MAX_PERF_BYTES = 2L shl 20
        const val PERF_LOG = "_perf_log.txt"
        const val SHARE_NAME = "kytyps5-crash.zip"
        const val LOGCAT_LINES = 4000
    }
}
