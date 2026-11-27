package com.kytyps5.android.settings

import android.text.Editable
import android.text.InputType
import android.text.TextWatcher
import android.view.View
import android.widget.EditText
import android.widget.LinearLayout
import com.kytyps5.android.library.EnvVars
import com.kytyps5.android.ui.Buttons
import com.kytyps5.android.ui.ModalDialog
import com.kytyps5.android.ui.OptionRow
import com.kytyps5.android.ui.Card
import com.kytyps5.android.ui.Shapes
import com.kytyps5.android.ui.Theme
import com.kytyps5.android.ui.dp

/** Per-game only: shipped config presets and environment variables. */
object GameTab {
    fun build(env: TabEnv): View = LinearLayout(env.activity).apply {
        orientation = LinearLayout.VERTICAL
        presetsSection(env)?.let { addView(it) }
        addView(variablesSection(env))
    }

    private fun presetsSection(env: TabEnv): View? {
        val game = (env.scope as? SettingsScope.Game)?.game ?: return null
        val titleId = env.host.presets.titleIdFor(game) ?: return null
        val presets = env.host.presets.available(titleId)
        if (presets.isEmpty()) return null
        val column = LinearLayout(env.activity).apply { orientation = LinearLayout.VERTICAL }
        presets.forEach { preset ->
            column.addView(
                OptionRow.toggle(env.activity, preset.name, preset.description, preset.id in env.draft.presetIds) { on ->
                    env.edit { it.copy(presetIds = if (on) it.presetIds + preset.id else it.presetIds - preset.id) }
                },
            )
        }
        return LinearLayout(env.activity).apply {
            orientation = LinearLayout.VERTICAL
            addView(OptionRow.sectionHeader(env.activity, "Game presets"))
            addView(OptionRow.note(env.activity, "Known-good config files for this game, written into its data folder before launch. Turning one off removes it again."))
            addView(column)
        }
    }

    private fun variablesSection(env: TabEnv): View {
        val activity = env.activity
        val errors = OptionRow.note(activity, "", Theme.DANGER)
        val field = EditText(activity).apply {
            setText(env.draft.envText)
            hint = "TU_DEBUG=sysmem"
            setHintTextColor(Theme.TEXT_FAINT)
            setTextColor(Theme.TEXT)
            typeface = Theme.MONO
            textSize = Theme.TEXT_CAPTION + 1f
            minLines = 4
            gravity = android.view.Gravity.TOP
            inputType = InputType.TYPE_CLASS_TEXT or InputType.TYPE_TEXT_FLAG_MULTI_LINE or InputType.TYPE_TEXT_FLAG_NO_SUGGESTIONS
            background = Shapes.interactive(activity, Theme.INK, Theme.INK, Theme.RADIUS_S, Theme.LINE, Theme.BORDER)
            setPadding(activity.dp(Theme.SPACE_M), activity.dp(Theme.SPACE_M), activity.dp(Theme.SPACE_M), activity.dp(Theme.SPACE_M))
        }
        field.addTextChangedListener(object : TextWatcher {
            override fun beforeTextChanged(s: CharSequence?, start: Int, count: Int, after: Int) = Unit
            override fun onTextChanged(s: CharSequence?, start: Int, before: Int, count: Int) = Unit
            override fun afterTextChanged(s: Editable?) {
                val text = s.toString()
                env.edit { it.copy(envText = text) }
                errors.text = EnvVars.parse(text).errors.joinToString("\n")
            }
        })
        val add = Buttons.secondary(activity, "Add a common variable") { pickPreset(env, field) }
        val column = LinearLayout(activity).apply {
            orientation = LinearLayout.VERTICAL
            addView(field)
            addView(errors)
            addView(add, LinearLayout.LayoutParams(LinearLayout.LayoutParams.WRAP_CONTENT, LinearLayout.LayoutParams.WRAP_CONTENT).apply {
                topMargin = activity.dp(Theme.SPACE_S)
            })
        }
        return OptionRow.option(
            activity, "Environment variables",
            "One KEY=VALUE per line, set before the game starts. These win over the global debug switches.",
            column,
        )
    }

    private fun pickPreset(env: TabEnv, field: EditText) {
        val activity = env.activity
        val list = LinearLayout(activity).apply { orientation = LinearLayout.VERTICAL }
        val dialog = ModalDialog(activity, "Common Turnip / Mesa variables")
        var shown: android.app.Dialog? = null
        EnvPresets.ALL.forEach { (line, why) ->
            list.addView(Card.choice(activity, line, why, selected = false) {
                val text = field.text.toString().trimEnd()
                field.setText(if (text.isEmpty()) line else "$text\n$line")
                shown?.dismiss()
            })
        }
        shown = dialog.content(list).secondary("Close").show()
    }
}
