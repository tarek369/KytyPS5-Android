package com.kytyps5.android.settings.options

/** Post-processing effects the renderer backend offers (ids follow CapyPS5's chain, GPL-2.0). */
object PostFx {
    val EFFECTS: List<Choice> = listOf(
        "sharpen" to "Sharpen", "bloom" to "Bloom", "blur" to "Blur", "crt" to "CRT", "scanlines" to "Scanlines",
        "vignette" to "Vignette", "chroma" to "Chromatic aberration", "grain" to "Film grain", "grade" to "Colour grade",
        "filmic" to "Filmic curve", "levels" to "Levels", "split" to "Split toning", "deband" to "Deband",
        "denoise" to "Denoise", "cartoon" to "Cartoon", "cel" to "Cel shading", "lens" to "Lens distortion",
        "pixelate" to "Pixelate", "mono" to "Monochrome",
    ).map { (id, label) -> Choice(label, id) }

    private val KNOWN = EFFECTS.map { it.value }.toSet()

    /** Known effect ids of a stored comma list, in catalog order, without duplicates. */
    fun parse(stored: String): List<String> {
        val wanted = stored.split(',').map { it.trim() }.filter { it in KNOWN }.toSet()
        return EFFECTS.map { it.value }.filter { it in wanted }
    }

    fun format(ids: Collection<String>): String = parse(ids.joinToString(",")).joinToString(",")

    fun toggled(stored: String, id: String, on: Boolean): String {
        val current = parse(stored)
        return format(if (on) current + id else current - id)
    }
}

/**
 * Resolves option values (global map plus a game's overrides) and turns them into the emulator's
 * command line and environment. Pure so the mapping is unit tested.
 */
object OptionValues {
    fun effective(def: OptionDef, global: Map<String, String>, game: Map<String, String> = emptyMap()): String {
        val candidate = game[def.key] ?: global[def.key]
        return candidate?.takeIf(def::isValid) ?: def.default
    }

    fun effectivePostFx(global: Map<String, String>, game: Map<String, String> = emptyMap()): String =
        PostFx.format(listOf(game[OptionCatalog.KEY_POSTFX] ?: global[OptionCatalog.KEY_POSTFX].orEmpty()))

    /** Drops unknown keys and invalid values, so stored garbage can never reach the command line. */
    fun sanitize(values: Map<String, String>): Map<String, String> =
        values.filter { (key, value) ->
            if (key == OptionCatalog.KEY_POSTFX) true else OptionCatalog.byKey(key)?.isValid(value) == true
        }.mapValues { (key, value) -> if (key == OptionCatalog.KEY_POSTFX) PostFx.format(value.split(',')) else value }

    fun launchEffect(global: Map<String, String>, game: Map<String, String>, context: LaunchContext): LaunchEffect {
        val fromTable = OptionCatalog.ALL.fold(LaunchEffect.NONE) { acc, def ->
            acc + def.effect(effective(def, global, game), context)
        }
        val fx = effectivePostFx(global, game)
        val postFx = if (fx.isEmpty()) LaunchEffect.NONE
        else LaunchEffect(env = listOf(OptionCatalog.ENV_POSTFX to fx))
        return fromTable + postFx
    }

    /** Value of the "Default resolution for Unreal games" option as a render-scale factor, or null for "same". */
    fun unrealScale(global: Map<String, String>, game: Map<String, String> = emptyMap()): String? =
        effective(OptionCatalog.UNREAL_SCALE, global, game).takeIf { it != OptionCatalog.UNREAL_OFF }
}
