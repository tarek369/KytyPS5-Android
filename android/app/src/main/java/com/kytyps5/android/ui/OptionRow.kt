package com.kytyps5.android.ui

import android.content.Context
import android.view.View
import android.view.ViewGroup
import android.widget.LinearLayout
import android.widget.Switch
import android.widget.TextView
import android.content.res.ColorStateList
import com.kytyps5.android.ui.Shapes.asTarget

/** Building blocks of a settings panel: section header, option (title + explanation + control) and toggle row. */
object OptionRow {
    fun sectionHeader(context: Context, text: String): View = Text.section(context, text).apply {
        setPadding(0, context.dp(Theme.SPACE_L), 0, context.dp(Theme.SPACE_S))
    }

    /** UPPERCASE title, one-line explanation, then [control] (segmented buttons, buttons, a field...). */
    fun option(context: Context, title: String, description: String, control: View): View =
        LinearLayout(context).apply {
            orientation = LinearLayout.VERTICAL
            setPadding(0, context.dp(Theme.SPACE_M), 0, context.dp(Theme.SPACE_M))
            addView(Text.option(context, title))
            if (description.isNotEmpty()) {
                addView(Text.description(context, description), spaced(context, Theme.SPACE_XS))
            }
            addView(control, spaced(context, Theme.SPACE_M))
        }

    /** Whole-row switch: title and explanation on the left, switch on the right; the row is the focus target. */
    fun toggle(context: Context, title: String, description: String, checked: Boolean, onChange: (Boolean) -> Unit): View {
        val switch = Switch(context).apply {
            isChecked = checked
            showText = false
            isClickable = false
            isFocusable = false
            thumbTintList = ColorStateList.valueOf(Theme.TEXT)
            trackTintList = ColorStateList(
                arrayOf(intArrayOf(android.R.attr.state_checked), intArrayOf()),
                intArrayOf(Theme.ACCENT, Theme.LINE),
            )
        }
        val texts = LinearLayout(context).apply {
            orientation = LinearLayout.VERTICAL
            addView(Text.option(context, title))
            if (description.isNotEmpty()) addView(Text.description(context, description), spaced(context, Theme.SPACE_XS))
        }
        return LinearLayout(context).apply {
            orientation = LinearLayout.HORIZONTAL
            gravity = android.view.Gravity.CENTER_VERTICAL
            minimumHeight = context.dp(Theme.TARGET_MIN + Theme.SPACE_M)
            setPadding(context.dp(Theme.SPACE_M), context.dp(Theme.SPACE_S), context.dp(Theme.SPACE_M), context.dp(Theme.SPACE_S))
            addView(texts, LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f))
            addView(switch, LinearLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT).apply {
                marginStart = context.dp(Theme.SPACE_M)
            })
            asTarget(Shapes.interactive(context, Theme.PANEL, Theme.RAISED_PRESSED, Theme.RADIUS_M, Theme.LINE, Theme.BORDER))
            setOnClickListener {
                switch.toggle()
                onChange(switch.isChecked)
            }
        }.withMargins(context)
    }

    /** One-line status text (dim) for a panel. */
    fun note(context: Context, text: String, color: Int = Theme.TEXT_DIM): TextView =
        Text.description(context, text).apply { setTextColor(color) }

    private fun View.withMargins(context: Context): View = apply {
        layoutParams = LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT).apply {
            topMargin = context.dp(Theme.SPACE_S)
            bottomMargin = context.dp(Theme.SPACE_S)
        }
    }

    private fun spaced(context: Context, topDp: Int) =
        LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT).apply {
            topMargin = context.dp(topDp)
        }
}
