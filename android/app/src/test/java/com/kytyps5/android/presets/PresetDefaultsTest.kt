package com.kytyps5.android.presets

import com.kytyps5.android.GpuDriverChoice
import java.io.File
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

/** defaultOn / preferredGpuDriver: manifest parsing, default-on resolution, driver preference. */
class PresetDefaultsTest {
    private fun manifest(extra: String = "", launch: String? = null): String {
        val parts = mutableListOf(""""schemaVersion":2""", """"id":"hybrid"""", """"name":"Hybrid"""", """"files":["a.ini"]""", """"target":"download_data"""")
        if (extra.isNotEmpty()) parts += extra
        launch?.let { parts += """"launch":$it""" }
        return parts.joinToString(",", "{", "}")
    }

    private fun parse(json: String) = PresetManifest.parse("PPSA21567", "hybrid", json)
    private fun ok(json: String) = (parse(json) as PresetManifest.Result.Ok).preset
    private fun invalid(json: String) = (parse(json) as PresetManifest.Result.Invalid).reason

    private fun preset(id: String, defaultOn: Boolean = false, driver: String? = null) = GamePreset(
        "PPSA21567", id, id, "", PresetTarget.DOWNLOAD_DATA, emptyList(),
        PresetLaunch(preferredGpuDriver = driver), defaultOn,
    )

    @Test
    fun newFieldsDefaultToOffAndNull() {
        val preset = ok(manifest())
        assertFalse(preset.defaultOn)
        assertNull(preset.launch.preferredGpuDriver)
    }

    @Test
    fun parsesDefaultOnAndPreferredDriver() {
        val preset = ok(manifest(""""defaultOn":true""", """{"preferredGpuDriver":"turnip-gen8-v37"}"""))
        assertTrue(preset.defaultOn)
        assertEquals("turnip-gen8-v37", preset.launch.preferredGpuDriver)
    }

    @Test
    fun rejectsBadValues() {
        assertTrue(invalid(manifest(""""defaultOn":"yes"""")).contains("defaultOn"))
        assertTrue(invalid(manifest(launch = """{"preferredGpuDriver":"../evil"}""")).contains("preferredGpuDriver"))
        assertTrue(invalid(manifest(launch = """{"preferredGpuDriver":"Turnip"}""")).contains("preferredGpuDriver"))
        assertTrue(invalid(manifest(launch = """{"preferredGpuDriver":""}""")).contains("preferredGpuDriver"))
        assertTrue(invalid(manifest(launch = """{"preferredGpuDriver":5}""")).contains("preferredGpuDriver"))
    }

    @Test
    fun shippedAstroDefaultsAreAstro720AndHybridOnly() {
        val root = File("src/main/assets/presets")
        val catalog = PresetCatalog(DirectoryPresetSource(root))
        val presets = catalog.forTitle("PPSA21567").associateBy { it.id }
        val defaults = setOf("astro720", "astrohybrid")
        for (id in defaults) {
            val preset = presets.getValue(id)
            assertTrue(preset.defaultOn)
            assertEquals("turnip-gen8-v37", preset.launch.preferredGpuDriver)
        }
        // astro720 sorts first, so its 720p game patch wins over the AstroHybrid one.
        assertEquals("astro720", catalog.forTitle("PPSA21567").first { it.defaultOn }.id)
        assertTrue(presets.filterKeys { it !in defaults }.values.none { it.defaultOn })
    }

    @Test
    fun defaultOnAppliesOnlyUntilTheUserSaves() {
        val available = listOf(preset("a", defaultOn = true), preset("b"))
        assertEquals(setOf("a"), PresetSelection.enabledIds(available, null))
        assertEquals(emptySet<String>(), PresetSelection.enabledIds(available, emptySet()))
        assertEquals(setOf("b"), PresetSelection.enabledIds(available, setOf("b")))
    }

    @Test
    fun preferredDriverIsFirstEnabledInCatalogOrder() {
        val available = listOf(preset("a", driver = "one"), preset("b", driver = "two"), preset("c"))
        assertEquals("one", PresetSelection.preferredDriver(available, setOf("a", "b")))
        assertEquals("two", PresetSelection.preferredDriver(available, setOf("b", "c")))
        assertNull(PresetSelection.preferredDriver(available, setOf("c")))
        assertNull(PresetSelection.preferredDriver(available, emptySet()))
    }

    @Test
    fun presetDriverBeatsGlobalOnlyWhenImportedAndNoGameOverride() {
        val imported = setOf("turnip-gen8-v37", "mainline")
        val pref = "turnip-gen8-v37"
        assertEquals(pref, GpuDriverChoice.resolve("mainline", null, imported::contains, pref))
        assertEquals(pref, GpuDriverChoice.resolve("", null, imported::contains, pref))
        assertEquals("mainline", GpuDriverChoice.resolve("mainline", null, imported::contains, "missing"))
        assertNull(GpuDriverChoice.resolve("", null, imported::contains, "missing"))
        assertEquals("mainline", GpuDriverChoice.resolve("", "mainline", imported::contains, pref))
        assertNull(GpuDriverChoice.resolve("mainline", "", imported::contains, pref))
    }
}
