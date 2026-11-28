package com.kytyps5.android.diagnostics

import java.nio.file.Files
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Test

class LiveKnobsTest {
    @Test
    fun setReplacesOrAddsOnlyItsOwnKey() {
        val text = "skip=ab12\nframegen=0\n"
        assertEquals("skip=ab12\nframegen=1\n", LiveKnobs.set(text, "framegen", 1))
        assertEquals("skip=ab12\nframegen=0\ngpu_pipe=1\n", LiveKnobs.set(text, "gpu_pipe", 1))
    }

    @Test
    fun nullRemovesTheKeyAndAnEmptyFileStaysEmpty() {
        assertEquals("skip=ab12\n", LiveKnobs.set("skip=ab12\nframegen=1\n", "framegen", null))
        assertEquals("", LiveKnobs.set("framegen=1\n", "framegen", null))
    }

    @Test
    fun getReadsIntegersOnly() {
        assertEquals(1, LiveKnobs.get("a=2\nframegen=1\n", "framegen"))
        assertNull(LiveKnobs.get("framegen=abc\n", "framegen"))
        assertNull(LiveKnobs.get("", "framegen"))
    }

    @Test
    fun fileRoundTripAndClearManagedKeepOtherKnobs() {
        val dir = Files.createTempDirectory("knobs").toFile()
        try {
            val file = LiveKnobsFile(dir)
            file.write("skip", 5)
            file.write(LiveKnobs.KEY_FRAMEGEN, 1)
            assertEquals(1, file.read(LiveKnobs.KEY_FRAMEGEN))
            file.clearManaged()
            assertNull(file.read(LiveKnobs.KEY_FRAMEGEN))
            assertEquals(5, file.read("skip"))
        } finally {
            dir.deleteRecursively()
        }
    }
}
