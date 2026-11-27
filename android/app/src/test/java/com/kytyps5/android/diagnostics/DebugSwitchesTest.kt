package com.kytyps5.android.diagnostics

import com.kytyps5.android.library.EnvVar
import java.io.File
import java.nio.file.Files
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test

class DebugSwitchesTest {
    @Test
    fun parsesKeyValueLinesAndSkipsCommentsAndBlanks() {
        val parsed = DebugSwitches.parse("# note\nTU_DEBUG=sysmem\n\nMESA_X = 1\n")
        assertTrue(parsed.isValid)
        assertEquals(listOf(EnvVar("TU_DEBUG", "sysmem"), EnvVar("MESA_X", "1")), parsed.vars)
    }

    @Test
    fun laterDuplicateWins() {
        assertEquals(listOf(EnvVar("A", "2")), DebugSwitches.parse("A=1\nA=2").vars)
    }

    @Test
    fun reportsLineNumberedErrors() {
        val parsed = DebugSwitches.parse("OK=1\nnope\nlower=1\n9BAD=1\n=x\nLD_PRELOAD=/x")
        assertFalse(parsed.isValid)
        assertEquals(5, parsed.errors.size)
        assertTrue(parsed.errors[0].startsWith("Line 2: expected KEY=VALUE"))
        assertTrue(parsed.errors[1].startsWith("Line 3: \"lower\""))
        assertTrue(parsed.errors[2].startsWith("Line 4"))
        assertTrue(parsed.errors[3].startsWith("Line 5"))
        assertTrue(parsed.errors[4].contains("cannot be changed"))
    }

    @Test
    fun valueMayContainEquals() {
        assertEquals("a=b", DebugSwitches.parse("K=a=b").vars.single().value)
    }

    @Test
    fun perGameWinsOverGlobal() {
        val merged = DebugSwitches.merge(
            listOf(EnvVar("A", "g"), EnvVar("B", "g")),
            listOf(EnvVar("A", "game")),
        )
        assertEquals(listOf(EnvVar("B", "g"), EnvVar("A", "game")), merged)
    }

    @Test
    fun logExportKeepsOnlyTheTail() {
        val dir = Files.createTempDirectory("log").toFile()
        try {
            val source = File(dir, "src").apply { writeText("0123456789") }
            val target = File(dir, "dst")
            assertTrue(LogExport.copyTail(source, target, 4))
            assertEquals("6789", target.readText())
            assertFalse(LogExport.copyTail(source, target, 100))
            assertEquals("0123456789", target.readText())
        } finally {
            dir.deleteRecursively()
        }
    }

    @Test
    fun missingLogIsReported() {
        val dir = Files.createTempDirectory("log").toFile()
        try {
            assertTrue(LogExport.prepare(dir) is LogExport.Prepared.Unavailable)
            File(dir, LogExport.SOURCE_NAME).writeText("hello")
            assertTrue(LogExport.prepare(dir) is LogExport.Prepared.Ready)
        } finally {
            dir.deleteRecursively()
        }
    }
}
