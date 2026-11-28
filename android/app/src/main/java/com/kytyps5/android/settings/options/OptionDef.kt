package com.kytyps5.android.settings.options

/** Which settings tab shows an option. */
enum class OptionTab { GRAPHICS, PERFORMANCE, CONTROLS, SYSTEM }

/** One selectable value of an option. [value] is what is stored; [label] is what the user reads. */
data class Choice(val label: String, val value: String)

/** Emulator command-line arguments and environment variables an option contributes to a launch. */
data class LaunchEffect(
    val args: List<String> = emptyList(),
    val env: List<Pair<String, String>> = emptyList(),
) {
    operator fun plus(other: LaunchEffect) = LaunchEffect(args + other.args, env + other.env)

    companion object {
        val NONE = LaunchEffect()
    }
}

/** What the game being launched looks like, for options that depend on it. */
data class LaunchContext(val isUnreal: Boolean = false, val deviceLanguage: Int = DEFAULT_LANGUAGE) {
    companion object {
        const val DEFAULT_LANGUAGE = 1
    }
}

/**
 * A launcher option backed by one emulator flag or KYTY_* environment variable. [default] is what
 * the emulator does without the option, so a value equal to it adds nothing to the command line.
 * [experimental] marks options whose backend may not be in the installed emulator build yet; they
 * are harmless then (an unknown environment variable is never read).
 * Option set and grouping adapted from CapyPS5 (github.com/Ghael-V/CapyPS5, GPL-2.0).
 */
data class OptionDef(
    val key: String,
    val tab: OptionTab,
    val title: String,
    val description: String,
    val choices: List<Choice>,
    val default: String,
    val experimental: Boolean = false,
    val effect: (value: String, context: LaunchContext) -> LaunchEffect,
) {
    fun labelOf(value: String): String = choices.firstOrNull { it.value == value }?.label ?: value
    fun isValid(value: String): Boolean = choices.any { it.value == value }
    val shownDescription: String get() = if (experimental) "$description (experimental)" else description
}
