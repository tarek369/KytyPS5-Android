package com.kytyps5.android.ui

import android.content.Context
import android.view.View
import android.widget.LinearLayout

/** Surface container; [interactive] cards also take focus and clicks. */
object Card {
    fun surface(context: Context, vararg children: View): LinearLayout = LinearLayout(context).apply {
        orientation = LinearLayout.VERTICAL
        background = Shapes.rounded(context, Theme.PANEL, Theme.RADIUS_M, Theme.LINE, Theme.BORDER)
        setPadding(context.dp(Theme.SPACE_M), context.dp(Theme.SPACE_M), context.dp(Theme.SPACE_M), context.dp(Theme.SPACE_M))
        children.forEach { addView(it) }
    }

    /** A choice card (radio-style): [selected] draws the accent outline; the whole card is the target. */
    fun choice(context: Context, title: String, detail: String, selected: Boolean, onClick: () -> Unit): View {
        val texts = LinearLayout(context).apply {
            orientation = LinearLayout.VERTICAL
            addView(Text.oneLine(Text.body(context, title)))
            if (detail.isNotEmpty()) addView(Text.oneLine(Text.description(context, detail)))
        }
        val mark = Text.title(context, if (selected) "●" else "○").apply {
            setTextColor(if (selected) Theme.ACCENT else Theme.TEXT_FAINT)
        }
        return LinearLayout(context).apply {
            orientation = LinearLayout.HORIZONTAL
            gravity = android.view.Gravity.CENTER_VERTICAL
            minimumHeight = context.dp(Theme.TARGET_MIN)
            setPadding(context.dp(Theme.SPACE_M), context.dp(Theme.SPACE_S), context.dp(Theme.SPACE_M), context.dp(Theme.SPACE_S))
            addView(mark, LinearLayout.LayoutParams(context.dp(Theme.SPACE_L + Theme.SPACE_S), LinearLayout.LayoutParams.WRAP_CONTENT))
            addView(texts, LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1f))
            isFocusable = true
            isClickable = true
            defaultFocusHighlightEnabled = false
            background = Shapes.interactive(context, Theme.PANEL, Theme.RAISED_PRESSED, Theme.RADIUS_M, Theme.LINE, Theme.BORDER, selected)
            layoutParams = LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, LinearLayout.LayoutParams.WRAP_CONTENT).apply {
                topMargin = context.dp(Theme.SPACE_S)
            }
            setOnClickListener { onClick() }
        }
    }
}
