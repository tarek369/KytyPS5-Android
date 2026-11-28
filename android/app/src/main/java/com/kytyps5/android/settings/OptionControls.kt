package com.kytyps5.android.settings

import android.view.View
import android.widget.LinearLayout
import com.kytyps5.android.settings.options.Choice
import com.kytyps5.android.settings.options.OptionCatalog
import com.kytyps5.android.settings.options.OptionDef
import com.kytyps5.android.settings.options.OptionTab
import com.kytyps5.android.settings.options.OptionValues
import com.kytyps5.android.settings.options.PostFx
import com.kytyps5.android.ui.OptionRow

/** Draws the table-driven options (settings/options) as rows of a settings tab. */
object OptionControls {
    fun tab(env: TabEnv, tab: OptionTab, skip: Set<String> = emptySet()): View =
        LinearLayout(env.activity).apply {
            orientation = LinearLayout.VERTICAL
            OptionCatalog.forTab(tab).filter { it.key !in skip }.forEach { addView(row(env, it)) }
        }

    fun row(env: TabEnv, def: OptionDef): View {
        val globalValue = OptionValues.effective(def, env.settings.options)
        val selected = if (env.isGame) env.draft.options[def.key] else OptionValues.effective(def, env.draft.options)
        val entries = def.choices.map<Choice, Pair<String, String?>> { it.label to it.value }
        val all = if (env.isGame) listOf<Pair<String, String?>>("Global (${def.labelOf(globalValue)})" to null) + entries else entries
        return OptionRow.choice(env.activity, def.title, def.shownDescription, all, selected) { value ->
            env.edit { it.withOption(def.key, value) }
        }
    }

    /** One switch per post-processing effect; the chain runs in the order of [PostFx.EFFECTS]. */
    fun postFx(env: TabEnv): View {
        val activity = env.activity
        val stored = if (env.isGame) env.draft.options[OptionCatalog.KEY_POSTFX] else env.draft.options[OptionCatalog.KEY_POSTFX].orEmpty()
        val globalFx = OptionValues.effectivePostFx(env.settings.options)
        val column = LinearLayout(activity).apply { orientation = LinearLayout.VERTICAL }
        if (env.isGame) column.addView(followGlobalRow(env, stored == null, globalFx))
        val active = PostFx.parse(stored ?: globalFx)
        val enabled = !env.isGame || stored != null
        PostFx.EFFECTS.forEach { effect: Choice ->
            column.addView(
                OptionRow.toggle(activity, effect.label, "", effect.value in active) { on ->
                    if (enabled) env.edit { it.withOption(OptionCatalog.KEY_POSTFX, PostFx.toggled(stored ?: globalFx, effect.value, on)) }
                },
            )
        }
        column.alpha = if (enabled) 1f else DISABLED_ALPHA
        return column
    }

    private fun followGlobalRow(env: TabEnv, following: Boolean, globalFx: String): View =
        OptionRow.toggle(
            env.activity, "Use global effects",
            if (globalFx.isEmpty()) "Global chain: none." else "Global chain: ${globalFx.replace(",", ", ")}.", following,
        ) { on ->
            env.edit { it.withOption(OptionCatalog.KEY_POSTFX, if (on) null else globalFx) }
            env.rebuild()
        }

    private const val DISABLED_ALPHA = 0.4f
}
