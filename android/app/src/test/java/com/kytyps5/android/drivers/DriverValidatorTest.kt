package com.kytyps5.android.drivers

import com.kytyps5.android.SyntheticElf
import java.nio.ByteBuffer
import org.junit.Assert.assertTrue
import org.junit.Test

class DriverValidatorTest {
    private val validator = DriverValidator(deviceSdk = 34)
    private val lib = "libvulkan_freedreno.so"

    private fun meta(minApi: Int = 28, library: String = lib) =
        """{"name":"Turnip","driverVersion":"1","minApi":$minApi,"libraryName":"$library"}"""

    private fun run(
        elf: ByteArray?,
        metaJson: String? = meta(),
        names: Set<String> = setOf("meta.json", lib),
        validator: DriverValidator = this.validator,
    ) = validator.validate(metaJson, names) { if (it == lib && elf != null) ByteBuffer.wrap(elf) else null }

    private fun rejection(result: DriverValidation): String = (result as DriverValidation.Rejected).message

    @Test
    fun acceptsAarch64SharedObject() {
        assertTrue(run(SyntheticElf.build()) is DriverValidation.Valid)
    }

    @Test
    fun rejectsMissingMeta() {
        assertTrue(rejection(run(SyntheticElf.build(), metaJson = null)).contains("no meta.json"))
    }

    @Test
    fun rejectsInvalidJson() {
        assertTrue(rejection(run(SyntheticElf.build(), metaJson = "{oops")).contains("not valid JSON"))
    }

    @Test
    fun rejectsMetaWithoutLibraryName() {
        assertTrue(rejection(run(SyntheticElf.build(), metaJson = """{"name":"x"}""")).contains("libraryName"))
    }

    @Test
    fun rejectsMissingLibrary() {
        assertTrue(rejection(run(null)).contains("does not contain $lib"))
    }

    @Test
    fun rejectsNonElf() {
        assertTrue(rejection(run("just text, long enough".toByteArray())).contains("no ELF header"))
    }

    @Test
    fun rejectsElf32AndBigEndian() {
        assertTrue(rejection(run(SyntheticElf.build(elfClass = 1))).contains("64-bit little-endian"))
        assertTrue(rejection(run(SyntheticElf.build(data = 2))).contains("64-bit little-endian"))
    }

    @Test
    fun rejectsExecutableWhichIsNotSharedObject() {
        assertTrue(rejection(run(SyntheticElf.build(type = 2))).contains("not a shared object"))
    }

    @Test
    fun rejectsWrongMachine() {
        assertTrue(rejection(run(SyntheticElf.build(machine = 62))).contains("arm64"))
    }

    @Test
    fun rejectsFourKibAlignment() {
        assertTrue(rejection(run(SyntheticElf.build(loadAlign = 0x1000))).contains("not aligned for 16 KiB pages"))
    }

    @Test
    fun acceptsFourKibAlignmentOnFourKibDevice() {
        val fourKib = DriverValidator(deviceSdk = 34, devicePageSize = 0x1000)
        assertTrue(run(SyntheticElf.build(loadAlign = 0x1000), validator = fourKib) is DriverValidation.Valid)
    }

    @Test
    fun acceptsLargerAlignment() {
        assertTrue(run(SyntheticElf.build(loadAlign = 0x10000)) is DriverValidation.Valid)
    }

    @Test
    fun rejectsNoLoadSegment() {
        assertTrue(rejection(run(SyntheticElf.build(loadSegments = 0))).contains("no loadable segments"))
    }

    @Test
    fun rejectsDesktopGlibc() {
        val glibc = SyntheticElf.build(needed = listOf("libm.so.6", "libc.so.6"))
        assertTrue(rejection(run(glibc)).contains("desktop Linux (glibc)"))
        val loader = SyntheticElf.build(needed = listOf("ld-linux-x86-64.so.2"))
        assertTrue(rejection(run(loader)).contains("ld-linux-x86-64.so.2"))
    }

    @Test
    fun rejectsWindowsPeByHeaderAndByName() {
        val pe = "MZ".toByteArray() + ByteArray(80)
        assertTrue(rejection(run(pe)).contains("Windows"))
        val byName = validator.validate(meta(library = "vulkan.dll"), setOf("meta.json", "vulkan.dll")) { null }
        assertTrue(rejection(byName).contains("Windows"))
    }

    @Test
    fun rejectsMinApiAboveDevice() {
        assertTrue(rejection(run(SyntheticElf.build(), metaJson = meta(minApi = 35))).contains("API 35"))
        assertTrue(run(SyntheticElf.build(), metaJson = meta(minApi = 34)) is DriverValidation.Valid)
    }

    @Test
    fun rejectsOversizedLibrary() {
        // Size rule is exercised with a capacity-only check: a 129 MiB heap buffer is cheap enough here.
        val oversized = ByteBuffer.allocate(((DriverValidator.MAX_LIBRARY_BYTES) + 1).toInt())
        val result = validator.validate(meta(), setOf("meta.json", lib)) { oversized }
        assertTrue(rejection(result).contains("larger than"))
    }

    @Test
    fun truncatedElfIsReportedNotThrown() {
        val cut = SyntheticElf.build().copyOf(70)
        assertTrue(rejection(run(cut)).contains("truncated"))
    }
}
