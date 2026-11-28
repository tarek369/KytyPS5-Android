package com.kytyps5.android.settings.options

/**
 * Every option of the Graphics, Performance, Controls and System tabs and the flag or variable it
 * drives. Flags are real options of src/main.cpp; KYTY_* variables marked experimental are read by
 * the renderer backend as it lands (names fixed with the backend work).
 */
object OptionCatalog {
    const val ENV_UPSCALER = "KYTY_UPSCALER"
    const val ENV_SHARPEN = "KYTY_SHARPEN"
    const val ENV_AA = "KYTY_AA"
    const val ENV_POSTFX = "KYTY_POSTFX"
    const val ENV_FRAMEGEN = "KYTY_FRAMEGEN"
    const val ENV_SHADOW_SCALE = "KYTY_SHADOW_SCALE"
    const val ENV_EARLY_DEPTH = "KYTY_EARLY_DEPTH"

    const val KEY_POSTFX = "postfx"
    const val KEY_UNREAL_SCALE = "unreal_scale"
    const val UNREAL_OFF = "off"

    private fun choices(vararg pairs: Pair<String, String>) = pairs.map { (value, label) -> Choice(label, value) }

    private fun env(name: String, skipValue: String) = { value: String, _: LaunchContext ->
        if (value == skipValue) LaunchEffect.NONE else LaunchEffect(env = listOf(name to value))
    }

    private fun flag(name: String) = { value: String, _: LaunchContext -> LaunchEffect(args = listOf(name, value)) }

    private val LANGUAGES = listOf(
        "auto" to "Same as device", "1" to "English (US)", "18" to "English (UK)", "0" to "Japanese", "2" to "French",
        "3" to "Spanish", "4" to "German", "5" to "Italian", "7" to "Portuguese", "17" to "Portuguese (Brazil)",
        "8" to "Russian", "9" to "Korean", "11" to "Chinese (Simplified)", "10" to "Chinese (Traditional)",
    ).map { (value, label) -> Choice(label, value) }

    private val ON_OFF = choices("1" to "On", "0" to "Off")

    val UNREAL_SCALE = OptionDef(
        KEY_UNREAL_SCALE, OptionTab.GRAPHICS, "Default resolution for Unreal games",
        "Unreal Engine titles are heavy; render them at a lower internal resolution unless the game sets its own. Ignored when the game has its own render scale.",
        choices(UNREAL_OFF to "Same as other games", "0.75" to "75%", "0.5" to "50%"), UNREAL_OFF,
    ) { _, _ -> LaunchEffect.NONE } // applied through LaunchOptions.effectiveRenderScale

    val ALL: List<OptionDef> = listOf(
        UNREAL_SCALE,
        OptionDef(
            "upscaler", OptionTab.GRAPHICS, "Upscaler", "How a lower internal resolution is stretched to the screen.",
            choices("default" to "Default", "fsr1" to "FSR 1", "gsr" to "Snapdragon GSR", "bilinear" to "Bilinear", "nearest" to "Nearest"),
            "default", experimental = true, effect = env(ENV_UPSCALER, "default"),
        ),
        OptionDef(
            "sharpen", OptionTab.GRAPHICS, "Sharpening (RCAS)", "Contrast-adaptive sharpening after upscaling.",
            choices("0" to "Off", "0.25" to "Low", "0.5" to "Medium", "0.75" to "High", "1" to "Max"),
            "0", experimental = true, effect = env(ENV_SHARPEN, "0"),
        ),
        OptionDef(
            "aa", OptionTab.GRAPHICS, "Anti-aliasing (SMAA)", "Smooths jagged edges with a post-process pass.",
            choices("off" to "Off", "smaa" to "SMAA"), "off", experimental = true, effect = env(ENV_AA, "off"),
        ),
        OptionDef(
            "shadow", OptionTab.GRAPHICS, "Shadow quality", "Renders shadow maps at a fraction of their size. Lower is faster.",
            choices("1.0" to "Full", "0.5" to "Half", "0.25" to "Quarter"), "1.0",
            experimental = true, effect = env(ENV_SHADOW_SCALE, "1.0"),
        ),
        OptionDef(
            "early_depth", OptionTab.GRAPHICS, "Early depth", "Depth pre-pass before shading; can speed up heavy scenes or break some games.",
            choices("auto" to "Game default", "1" to "On", "0" to "Off"), "auto",
            experimental = true, effect = env(ENV_EARLY_DEPTH, "auto"),
        ),
        OptionDef(
            "framegen", OptionTab.PERFORMANCE, "Frame generation", "CapyPS5 Framegen: inserts generated frames between real ones when the game runs below the 60 Hz tick. Adds about one frame of latency; can be toggled in the pause menu.",
            choices("0" to "Off", "1" to "On"), "0", experimental = true, effect = env(ENV_FRAMEGEN, "0"),
        ),
        OptionDef(
            "async_shaders", OptionTab.PERFORMANCE, "Async shader compile",
            "Builds shaders on worker threads; a draw whose pipeline is not ready is skipped instead of stalling.",
            ON_OFF, "1", effect = { v, _ -> if (v == "1") LaunchEffect.NONE else LaunchEffect(args = listOf("--async-shaders", v)) },
        ),
        OptionDef(
            "shader_threads", OptionTab.PERFORMANCE, "Shader threads", "Worker threads for shader translation.",
            choices("0" to "Automatic", "2" to "2", "4" to "4", "6" to "6"), "0",
            effect = { v, _ -> if (v == "0") LaunchEffect.NONE else LaunchEffect(args = listOf("--shader-threads", v)) },
        ),
        OptionDef(
            "shader_cache", OptionTab.PERFORMANCE, "Shader disk cache", "Remembers translated shaders so later runs start with less stutter.",
            choices("0" to "Off", "1" to "On"), "0",
            effect = { v, _ -> if (v == "0") LaunchEffect.NONE else LaunchEffect(args = listOf("--shader-disk-cache", v)) },
        ),
        OptionDef(
            "frame_limit", OptionTab.PERFORMANCE, "Frame limit", "Virtual vblank rate; lower values cap the frame rate in whole steps of 60 Hz.",
            choices("60" to "60 (off)", "30" to "30", "20" to "20", "15" to "15"), "60",
            effect = { v, _ -> if (v == "60") LaunchEffect.NONE else LaunchEffect(args = listOf("--vblank-frequency", v)) },
        ),
        OptionDef(
            "frames_in_flight", OptionTab.PERFORMANCE, "Frames in flight", "How far the game may run ahead of the GPU. 0 never waits.",
            choices("0" to "0", "1" to "1", "2" to "2", "3" to "3", "4" to "4"), "1",
            effect = { v, _ -> if (v == "1") LaunchEffect.NONE else LaunchEffect(args = listOf("--gpu-frames-in-flight", v)) },
        ),
        OptionDef(
            "present_mode", OptionTab.PERFORMANCE, "Present mode", "Mailbox is lowest latency without tearing; Fifo is the power-saving vsync.",
            choices("Mailbox" to "Mailbox", "Fifo" to "Fifo", "Immediate" to "Immediate"), "Mailbox",
            effect = { v, _ -> if (v == "Mailbox") LaunchEffect.NONE else LaunchEffect(args = listOf("--present-mode", v)) },
        ),
        OptionDef(
            "vibration", OptionTab.CONTROLS, "Controller vibration", "Strength of rumble on a connected controller.",
            choices("100" to "Full", "50" to "Half", "0" to "Off"), "100",
            effect = { v, _ -> if (v == "100") LaunchEffect.NONE else LaunchEffect(args = listOf("--controller-vibration", v)) },
        ),
        OptionDef(
            "language", OptionTab.SYSTEM, "Console language", "System language the game sees.",
            LANGUAGES, "auto", effect = { v, ctx ->
                LaunchEffect(args = listOf("--console-language", if (v == "auto") ctx.deviceLanguage.toString() else v))
            },
        ),
        OptionDef(
            "network", OptionTab.SYSTEM, "Network", "Lets the game use this device's network connection.",
            choices("false" to "Off", "true" to "On"), "false",
            effect = { v, _ -> if (v == "false") LaunchEffect.NONE else LaunchEffect(args = listOf("--network-connected", v)) },
        ),
    )

    private val BY_KEY = ALL.associateBy { it.key }

    fun byKey(key: String): OptionDef? = BY_KEY[key]
    fun forTab(tab: OptionTab): List<OptionDef> = ALL.filter { it.tab == tab }
}
