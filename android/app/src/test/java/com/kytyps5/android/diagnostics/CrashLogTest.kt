package com.kytyps5.android.diagnostics

import java.io.ByteArrayInputStream
import java.io.File
import java.nio.file.Files
import java.util.zip.ZipInputStream
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNotNull
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

class CrashLogTest {
    private val fatalLog = """
        some startup noise
        GPU fatal: GPU device lost: vkQueueSubmit failed: ErrorDeviceLost (-4), exit 66
        --- Build ---
        kyty 1.2.3
        --- Error ---
        The GPU driver reset the device.

        vkQueueSubmit failed: ErrorDeviceLost (-4).
        in gpuFatal.cpp:190
    """.trimIndent()

    @Test
    fun cleanLogHasNoError() {
        assertNull(CrashLog.detect("all good\nframe: 10, fps: 60\n"))
    }

    @Test
    fun errorBlockAndExitCodeAreExtracted() {
        val error = CrashLog.detect(fatalLog)
        assertNotNull(error)
        assertEquals("Error", error!!.title)
        assertEquals(66, error.exitCode)
        assertTrue(error.text.startsWith("The GPU driver reset the device."))
        assertTrue(error.text.contains("gpuFatal.cpp:190"))
    }

    @Test
    fun lastBlockWinsAndFatalErrorsAreNamed() {
        val log = "--- Error ---\nold problem\n--- Build ---\nx\n--- Fatal Error ---\nNot implemented (foo)\nin a.cpp:1\n"
        val error = CrashLog.detect(log)!!
        assertEquals("Fatal error", error.title)
        assertTrue(error.text.startsWith("Not implemented (foo)"))
    }

    @Test
    fun gpuFatalLineAloneStillReportsAnError() {
        val error = CrashLog.detect("GPU fatal: Out of GPU memory: vkAllocate failed, exit 67\n")!!
        assertEquals("GPU error", error.title)
        assertEquals(67, error.exitCode)
    }

    @Test
    fun runDescriptionListsGameErrorArgumentsAndEnvironment() {
        val run = RunRecord("/g/CUSA1", "Game", 5L, 0L, listOf("--game", "/g/CUSA1"), listOf("KYTY_AA=smaa"), "Turnip 26")
        val text = CrashLog.describeRun(run, DetectedError("Error", "boom", 66))
        assertTrue(text.contains("Game: Game"))
        assertTrue(text.contains("Error: Error (exit 66)"))
        assertTrue(text.contains("  --game"))
        assertTrue(text.contains("  KYTY_AA=smaa"))
        assertTrue(CrashLog.describeDevice(mapOf("Device" to "Pad 1"), "").contains("GPU driver: system"))
    }

    @Test
    fun bundleIsAZipWithEveryPart() {
        val bytes = CrashLog.zip(listOf(BundlePart("run.txt", "a".toByteArray()), BundlePart("_kyty.txt", "log".toByteArray())))
        val names = ZipInputStream(ByteArrayInputStream(bytes)).use { zip -> generateSequence { zip.nextEntry }.map { it.name }.toList() }
        assertEquals(listOf("run.txt", "_kyty.txt"), names)
        assertEquals("kytyps5-crash-20260101-120000.zip", CrashLog.bundleName("20260101-120000"))
    }

    @Test
    fun runMarkerRoundTripsAndRemembersCleanExit() {
        val dir: File = Files.createTempDirectory("marker").toFile()
        try {
            val marker = RunMarker(dir)
            assertNull(marker.read())
            val run = RunRecord("/g", "T", 1L, 99L, listOf("a", "b"), listOf("K=V"), "d")
            marker.begin(run)
            assertEquals(run, marker.read())
            marker.markCleanExit()
            assertTrue(marker.read()!!.cleanExit)
            marker.clear()
            assertNull(marker.read())
        } finally {
            dir.deleteRecursively()
        }
    }
}
