package com.kytyps5.android.settings

import com.kytyps5.android.LaunchOptions
import com.kytyps5.android.RenderScale
import com.kytyps5.android.library.GameSettings
import com.kytyps5.android.settings.options.DeviceLanguage
import com.kytyps5.android.settings.options.LaunchContext
import com.kytyps5.android.settings.options.OptionCatalog
import com.kytyps5.android.settings.options.OptionValues
import com.kytyps5.android.settings.options.PostFx
import java.util.Locale
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

class OptionValuesTest {
    private val ctx = LaunchContext(isUnreal = false, deviceLanguage = 4)

    @Test
    fun defaultsAddOnlyTheLanguage() {
        val effect = OptionValues.launchEffect(emptyMap(), emptyMap(), ctx)
        assertEquals(listOf("--console-language", "4"), effect.args)
        assertTrue(effect.env.isEmpty())
    }

    @Test
    fun experimentalOptionsUseTheCoordinatedEnvNames() {
        val global = mapOf(
            "upscaler" to "fsr1", "sharpen" to "0.5", "aa" to "smaa", "framegen" to "1", "postfx" to "bloom,crt",
        )
        val env = OptionValues.launchEffect(global, emptyMap(), ctx).env.toMap()
        assertEquals("fsr1", env["KYTY_UPSCALER"])
        assertEquals("0.5", env["KYTY_SHARPEN"])
        assertEquals("smaa", env["KYTY_AA"])
        assertEquals("1", env["KYTY_FRAMEGEN"])
        assertEquals("bloom,crt", env["KYTY_POSTFX"])
    }

    @Test
    fun realFlagsMapToEmulatorArguments() {
        val args = OptionValues.launchEffect(
            mapOf(
                "async_shaders" to "0", "shader_threads" to "4", "shader_cache" to "1", "frame_limit" to "30",
                "frames_in_flight" to "2", "present_mode" to "Fifo", "vibration" to "50", "network" to "true", "language" to "9",
            ),
            emptyMap(), ctx,
        ).args
        listOf(
            "--async-shaders" to "0", "--shader-threads" to "4", "--shader-disk-cache" to "1", "--vblank-frequency" to "30",
            "--gpu-frames-in-flight" to "2", "--present-mode" to "Fifo", "--controller-vibration" to "50",
            "--network-connected" to "true", "--console-language" to "9",
        ).forEach { (flag, value) ->
            val index = args.indexOf(flag)
            assertTrue("$flag missing", index >= 0)
            assertEquals(value, args[index + 1])
        }
    }

    @Test
    fun gameOverridesBeatGlobalValuesAndOtherKeysStayGlobal() {
        val env = OptionValues.launchEffect(
            mapOf("upscaler" to "gsr", "aa" to "smaa"), mapOf("upscaler" to "nearest"), ctx,
        ).env.toMap()
        assertEquals("nearest", env["KYTY_UPSCALER"])
        assertEquals("smaa", env["KYTY_AA"])
    }

    @Test
    fun invalidStoredValuesFallBackToDefaultsAndAreDropped() {
        val clean = OptionValues.sanitize(mapOf("upscaler" to "bogus", "nope" to "1", "aa" to "smaa", "postfx" to "blur,evil,bloom"))
        assertEquals(mapOf("aa" to "smaa", "postfx" to "bloom,blur"), clean)
        val env = OptionValues.launchEffect(mapOf("upscaler" to "bogus"), emptyMap(), ctx).env
        assertTrue(env.isEmpty())
    }

    @Test
    fun postFxChainKeepsCatalogOrderWithoutDuplicates() {
        assertEquals("bloom,crt", PostFx.toggled("crt", "bloom", true))
        assertEquals("crt", PostFx.toggled("bloom,crt", "bloom", false))
        assertEquals(listOf("sharpen", "blur"), PostFx.parse("blur, sharpen,blur,unknown"))
    }

    @Test
    fun unrealDefaultResolutionAppliesOnlyToUnrealGamesWithoutTheirOwnScale() {
        val unrealScale = OptionValues.unrealScale(mapOf(OptionCatalog.KEY_UNREAL_SCALE to "0.5"))
        assertEquals("0.5", unrealScale)
        assertNull(OptionValues.unrealScale(emptyMap()))
        fun resolve(isUnreal: Boolean, game: GameSettings) = LaunchOptions.resolve(
            com.kytyps5.android.Resolution.HD_720, false, true, game, RenderScale.NATIVE, false, isUnreal, unrealScale,
        ).renderScale
        assertEquals(RenderScale.HALF, resolve(true, GameSettings.DEFAULT))
        assertEquals(RenderScale.NATIVE, resolve(false, GameSettings.DEFAULT))
        assertEquals(RenderScale.THREE_QUARTER, resolve(true, GameSettings(renderScale = RenderScale.THREE_QUARTER)))
    }

    @Test
    fun deviceLanguageMapsLocalesToConsoleIds() {
        assertEquals(1, DeviceLanguage.consoleId(Locale.US))
        assertEquals(18, DeviceLanguage.consoleId(Locale.UK))
        assertEquals(22, DeviceLanguage.consoleId(Locale.CANADA_FRENCH))
        assertEquals(11, DeviceLanguage.consoleId(Locale.SIMPLIFIED_CHINESE))
        assertEquals(10, DeviceLanguage.consoleId(Locale.TRADITIONAL_CHINESE))
        assertEquals(1, DeviceLanguage.consoleId(Locale("xx")))
    }

    @Test
    fun gameSettingsKeepOptionOverridesThroughJson() {
        val settings = GameSettings(options = mapOf("aa" to "smaa", "bogus" to "x"))
        val back = GameSettings.fromJson(settings.toJson())
        assertEquals(mapOf("aa" to "smaa"), back.options)
    }
}
