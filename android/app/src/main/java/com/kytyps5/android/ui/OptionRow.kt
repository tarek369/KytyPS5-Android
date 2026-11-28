package com.kytyps5.android.ui

import android.app.Activity
import android.content.Context
import android.text.TextUtils
import android.view.Gravity
import android.view.View
import android.view.ViewGroup
import android.widget.LinearLayout
import android.widget.TextView
import com.kytyps5.android.ui.Shapes.asTarget

/**
 * Settings rows in CapyPS5's style: a rounded card with the option name and a grey explanation on the
 * left and the current value (blue) on the right. A [choice] row opens a list dialog, a [toggle] row
 * flips On / Off in place, an [option] row holds its own control (buttons, a field) under the text.
 */
object OptionRow {
    private const val VALUE_MAX_DP = 240

    fun sectionHeader(context: Context, text: String): View = Text.section(context, text).apply {
        setPadding(context.dp(Theme.SPACE_XS), context.dp(Theme.SPACE_L), 0, context.dp(Theme.SPACE_S))
    }

    /** Title, one-line explanation, then [control] (buttons, a field...) inside one card. */
    fun option(context: Context, title: String, description: String, control: View): View =
        LinearLayout(context).apply {
            orientation = LinearLayout.VERTICAL
            background = Shapes.rounded(context, Theme.PANEL, Theme.RADIUS_M)
            setPadding(context.dp(ROW_X), context.dp(ROW_Y), context.dp(ROW_X), context.dp(ROW_Y))
            addView(Text.option(context, title))
            if (description.isNotEmpty()) addView(Text.description(context, description), spaced(context, 2))
            addView(control, spaced(context, Theme.SPACE_S + 4))
        }.withMargins(context)

    /** Row with the name and explanation on the left and [value] on the right; the whole row is the target. */
    fun valueRow(context: Context, title: String, description: String, value: String, danger: Boolean = false, onClick: () -> Unit): View {
        val valueView = valueText(context, value)
        return valueRowOf(context, title, description, valueView, danger, onClick)
    }

    /** One-of-N row: shows the label of [selected] and opens a dialog listing every entry. */
    fun <T> choice(
        activity: Activity,
        title: String,
        description: String,
        entries: List<Pair<String, T>>,
        selected: T,
        onPick: (T) -> Unit,
    ): View {
        var index = entries.indexOfFirst { it.second == selected }
        val valueView = valueText(activity, entries.getOrNull(index)?.first.orEmpty())
        return valueRowOf(activity, title, description, valueView, false) {
            ChoiceDialog.show(activity, title, entries.map { it.first }, index) { picked ->
                index = picked
                valueView.text = entries[picked].first
                onPick(entries[picked].second)
            }
        }
    }

    /** Whole-row On / Off option; the value text follows the state at once. */
    fun toggle(context: Context, title: String, description: String, checked: Boolean, onChange: (Boolean) -> Unit): View {
        var state = checked
        val valueView = valueText(context, onOff(state))
        return valueRowOf(context, title, description, valueView, false) {
            state = !state
            valueView.text = onOff(state)
            onChange(state)
        }
    }

    /** One-line status text (dim) for a panel. */
    fun note(context: Context, text: String, color: Int = Theme.TEXT_DIM): TextView =
        Text.description(context, text).apply { setTextColor(color) }

    private fun onOff(on: Boolean) = if (on) "On" else "Off"

    private fun valueText(context: Context, value: String) = TextView(context).apply {
        text = value
        textSize = Theme.TEXT_BODY
        setTextColor(Theme.ACCENT)
        typeface = Theme.SEMIBOLD
        gravity = Gravity.END or Gravity.CENTER_VERTICAL
        maxLines = 2
        ellipsize = TextUtils.TruncateAt.END
        maxWidth = context.dp(VALUE_MAX_DP)
        includeFontPadding = false
    }

    private fun valueRowOf(context: Context, title: String, description: String, valueView: TextView, danger: Boolean, onClick: () -> Unit): View {
        val texts = LinearLayout(context).apply {
            orientation = LinearLayout.VERTICAL
            addView(Text.option(context, title).apply { if (danger) setTextColor(Theme.DANGER) })
            if (description.isNotEmpty()) addView(Text.description(context, description), spaced(context, 2))
        }
        return LinearLayout(context).apply {
            orientation = LinearLayout.HORIZONTAL
            gravity = Gravity.CENTER_VERTICAL
            minimumHeight = context.dp(Theme.TARGET_MIN + Theme.SPACE_M)
            setPadding(context.dp(ROW_X), context.dp(ROW_Y), context.dp(ROW_X), context.dp(ROW_Y))
            addView(texts, LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f))
            addView(valueView, LinearLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT).apply {
                marginStart = context.dp(Theme.SPACE_M - 4)
            })
            asTarget(Shapes.row(context))
            setOnClickListener { onClick() }
        }.withMargins(context)
    }

    private fun View.withMargins(context: Context): View = apply {
        layoutParams = LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT).apply {
            bottomMargin = context.dp(Theme.SPACE_S)
        }
    }

    private fun spaced(context: Context, topDp: Int) =
        LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT).apply {
            topMargin = context.dp(topDp)
        }

    private const val ROW_X = 18
    private const val ROW_Y = 14
}
