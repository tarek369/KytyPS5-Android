package com.kytyps5.android.settings

import android.app.Dialog
import android.view.View
import android.widget.LinearLayout
import com.kytyps5.android.settings.options.Choice
import com.kytyps5.android.settings.options.OptionCatalog
import com.kytyps5.android.settings.options.OptionDef
import com.kytyps5.android.settings.options.OptionTab
import com.kytyps5.android.settings.options.OptionValues
import com.kytyps5.android.settings.options.PostFx
import com.kytyps5.android.ui.Buttons
import com.kytyps5.android.ui.Card
import com.kytyps5.android.ui.ModalDialog
import com.kytyps5.android.ui.OptionRow
import com.kytyps5.android.ui.Theme
import com.kytyps5.android.ui.dp

/** Draws the table-driven options (settings/options) as rows of a settings tab. */
object OptionControls {
    /** Up to this many choices fit as a segmented control; more open a picker dialog. */
    private const val MAX_SEGMENTS = 4

    fun tab(env: TabEnv, tab: OptionTab, skip: Set<String> = emptySet()): View =
        LinearLayout(env.activity).apply {
            orientation = LinearLayout.VERTICAL
            OptionCatalog.forTab(tab).filter { it.key !in skip }.forEach { addView(row(env, it)) }
        }

    fun row(env: TabEnv, def: OptionDef): View {
        val globalValue = OptionValues.effective(def, env.settings.options)
        val selected = if (env.isGame) env.draft.options[def.key] else OptionValues.effective(def, env.draft.options)
        return if (def.choices.size <= MAX_SEGMENTS) segmented(env, def, selected, globalValue) else picker(env, def, selected, globalValue)
    }

    private fun segmented(env: TabEnv, def: OptionDef, selected: String?, globalValue: String): View =
        env.choice(
            title = def.title,
            description = def.shownDescription,
            values = def.choices.map { it.value },
            label = def::labelOf,
            selected = selected,
            global = globalValue,
        ) { value -> env.edit { it.withOption(def.key, value) } }

    private fun picker(env: TabEnv, def: OptionDef, selected: String?, globalValue: String): View {
        val activity = env.activity
        val current = selected?.let(def::labelOf) ?: "Global (${def.labelOf(globalValue)})"
        val button = Buttons.secondary(activity, current) { openPicker(env, def, selected, globalValue) }
        return OptionRow.option(activity, def.title, def.shownDescription, button)
    }

    private fun openPicker(env: TabEnv, def: OptionDef, selected: String?, globalValue: String) {
        val activity = env.activity
        val list = LinearLayout(activity).apply { orientation = LinearLayout.VERTICAL }
        var dialog: Dialog? = null
        fun add(value: String?, label: String) {
            list.addView(Card.choice(activity, label, "", selected == value) {
                env.edit { it.withOption(def.key, value) }
                dialog?.dismiss()
                env.rebuild()
            })
        }
        if (env.isGame) add(null, "Global (${def.labelOf(globalValue)})")
        def.choices.forEach { add(it.value, it.label) }
        dialog = ModalDialog(activity, def.title).content(list).secondary("Close").show()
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

    fun spacer(env: TabEnv): View = View(env.activity).apply {
        minimumHeight = env.activity.dp(Theme.SPACE_S)
    }

    private const val DISABLED_ALPHA = 0.4f
}
