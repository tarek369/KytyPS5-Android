package com.kytyps5.android.diagnostics

import java.io.File
import java.nio.file.Files
import org.junit.After
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Before
import org.junit.Test

class CrashSentinelTest {
    private lateinit var dir: File
    private lateinit var sentinel: CrashSentinel

    @Before
    fun setUp() {
        dir = Files.createTempDirectory("sentinel").toFile()
        sentinel = CrashSentinel(dir)
    }

    @After
    fun tearDown() {
        dir.deleteRecursively()
    }

    @Test
    fun startsEmpty() {
        assertNull(sentinel.read())
        assertFalse(CrashSentinel.shouldRevert(null))
    }

    @Test
    fun armWritesFirstAttempt() {
        assertEquals(SentinelState("turnip", 1, "/g"), sentinel.arm("turnip", "/g"))
        assertEquals(SentinelState("turnip", 1, "/g"), sentinel.read())
    }

    @Test
    fun repeatedFailuresWithSameDriverCount_andTriggerRevert() {
        sentinel.arm("turnip", "/g")
        val second = sentinel.arm("turnip", "/g")
        assertEquals(2, second.attempts)
        assertTrue(CrashSentinel.shouldRevert(sentinel.read()))
    }

    @Test
    fun singleFailureDoesNotRevert() {
        sentinel.arm("turnip", "/g")
        assertFalse(CrashSentinel.shouldRevert(sentinel.read()))
    }

    @Test
    fun differentDriverRestartsTheCount() {
        sentinel.arm("a", "/g")
        assertEquals(1, sentinel.arm("b", "/g").attempts)
    }

    @Test
    fun clearRemovesTheMarker() {
        sentinel.arm("turnip", "/g")
        sentinel.clear()
        assertNull(sentinel.read())
        assertEquals(1, sentinel.arm("turnip", "/g").attempts)
    }

    @Test
    fun corruptFileReadsAsNoSentinel() {
        File(dir, CrashSentinel.FILE_NAME).writeText("{not json")
        assertNull(sentinel.read())
    }

    @Test
    fun graphicsSignalClearsOnlyOnFrameTitle() {
        sentinel.arm("turnip", "/g")
        GraphicsInitSignal.install(sentinel)
        GraphicsInitSignal.onFrameTitle("[Release] Game, frame: 0, fps: 0")
        assertNull(sentinel.read())
    }

    @Test
    fun graphicsSignalIgnoresOtherTitles() {
        sentinel.arm("turnip", "/g")
        GraphicsInitSignal.install(sentinel)
        GraphicsInitSignal.onFrameTitle("Loading")
        assertEquals(1, sentinel.read()?.attempts)
        GraphicsInitSignal.onGraphicsInitialised()
        assertNull(sentinel.read())
    }
}
