package com.kytyps5.android.presets

import java.io.File
import org.json.JSONObject
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test

/**
 * The GTA VI presets (patch sites researched by HSgod) ship once per title ID. Each carries a
 * byte-pattern mods JSON built from the game's own 64-byte contexts, so another game version is
 * skipped by the loader. Nothing may be default-on until the game has been tested.
 */
class ShippedGta6PresetsTest {
    private val titleIds = listOf("PPSA01547", "PPSA29660", "PPSA38500")
    private val presetIds = setOf("fps60", "res50", "res40", "lowfx", "perf-all")
    private val warnings = mutableListOf<String>()
    private val catalog = PresetCatalog(DirectoryPresetSource(File("src/main/assets/${PresetCatalog.ASSET_ROOT}"))) { warnings += it }
    private val hex = Regex("^([0-9A-F]{2}|\\?\\?)+$")

    private fun patchOf(titleId: String, id: String): JSONObject {
        val preset = catalog.forTitle(titleId).single { it.id == id }
        return JSONObject(String(catalog.launchFileBytes(preset, requireNotNull(preset.launch.gamePatch))))
    }

    private fun modNames(titleId: String, id: String): List<String> {
        val mods = patchOf(titleId, id).getJSONArray("mods")
        return (0 until mods.length()).map { mods.getJSONObject(it).getString("name") }
    }

    @Test
    fun everyTitleIdHasTheSamePresets() {
        for (titleId in titleIds) {
            assertEquals(titleId, presetIds, catalog.forTitle(titleId).map { it.id }.toSet())
        }
        assertEquals(emptyList<String>(), warnings)
    }

    @Test
    fun presetsAreOffByDefaultAndSayTheyAreUntested() {
        for (titleId in titleIds) for (preset in catalog.forTitle(titleId)) {
            val tag = "$titleId/${preset.id}"
            assertFalse(tag, preset.defaultOn)
            assertTrue(tag, "Untested on KytyPS5 Android; for v01.002.001 only" in preset.description)
            assertTrue(tag, "HSgod (ps5-fpsunlocker-gta6)" in preset.description)
            assertTrue(tag, preset.files.isEmpty())
        }
    }

    @Test
    fun gamePatchesAreUniquePatternEntriesForTheirOwnTitle() {
        for (titleId in titleIds) for (presetId in presetIds) {
            val tag = "$titleId/$presetId"
            val patch = patchOf(titleId, presetId)
            assertEquals(tag, titleId, patch.getString("id"))
            assertEquals(tag, "eboot.bin", patch.getString("process"))
            val mods = patch.getJSONArray("mods")
            assertTrue(tag, mods.length() > 0)
            for (m in 0 until mods.length()) {
                val memory = mods.getJSONObject(m).getJSONArray("memory")
                assertTrue(tag, memory.length() > 0)
                for (e in 0 until memory.length()) {
                    val entry = memory.getJSONObject(e)
                    val pattern = entry.getString("pattern")
                    val bytes = entry.getString("patch")
                    assertTrue(tag, hex.matches(pattern) && hex.matches(bytes))
                    assertEquals(tag, 64, pattern.length / 2)
                    assertEquals(tag, 32, entry.getInt("offset"))
                    assertTrue(tag, 32 + bytes.length / 2 <= 64)
                    assertFalse(tag, entry.has("occurrences"))
                }
            }
        }
    }

    @Test
    fun perfAllCombinesFpsAndResolution() {
        val all = modNames("PPSA01547", "perf-all")
        assertTrue(modNames("PPSA01547", "fps60").all { it in all })
        assertTrue(modNames("PPSA01547", "res50").all { it in all })
        assertTrue(all.any { it.startsWith("Motion blur off") })
    }
}
