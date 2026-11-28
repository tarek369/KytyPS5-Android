package com.kytyps5.android.ui

import android.content.Context
import android.view.Gravity
import android.view.View
import android.view.ViewGroup
import android.widget.LinearLayout

/** Surface container; [choice] rows are the targets of choice dialogs. */
object Card {
    fun surface(context: Context, vararg children: View): LinearLayout = LinearLayout(context).apply {
        orientation = LinearLayout.VERTICAL
        background = Shapes.rounded(context, Theme.DIALOG, Theme.RADIUS_L, Theme.LINE, Theme.BORDER)
        val pad = context.dp(Theme.SPACE_L)
        setPadding(pad, pad, pad, pad)
        children.forEach { addView(it) }
    }

    /** A choice row: [selected] draws the soft blue fill and blue text, with a check on the right. */
    fun choice(context: Context, title: String, detail: String, selected: Boolean, onClick: () -> Unit): View {
        val texts = LinearLayout(context).apply {
            orientation = LinearLayout.VERTICAL
            addView(Text.body(context, title, if (selected) Theme.ACCENT else Theme.TEXT).apply { typeface = Theme.SEMIBOLD })
            if (detail.isNotEmpty()) addView(Text.oneLine(Text.description(context, detail)))
        }
        val mark = Icons.view(context, com.kytyps5.android.R.drawable.ic_check, Theme.ACCENT, CHECK_DP).apply {
            visibility = if (selected) View.VISIBLE else View.INVISIBLE
        }
        return LinearLayout(context).apply {
            orientation = LinearLayout.HORIZONTAL
            gravity = Gravity.CENTER_VERTICAL
            minimumHeight = context.dp(Theme.TARGET_MIN)
            setPadding(context.dp(Theme.SPACE_M), context.dp(Theme.SPACE_S), context.dp(Theme.SPACE_M), context.dp(Theme.SPACE_S))
            addView(texts, LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f))
            addView(mark)
            isFocusable = true
            isClickable = true
            defaultFocusHighlightEnabled = false
            background = Shapes.interactive(
                context, if (selected) Theme.ACCENT_SOFT else android.graphics.Color.TRANSPARENT, Theme.RAISED,
                Theme.RADIUS_M, ringColor = Theme.ACCENT, ringDp = Theme.BORDER,
            )
            layoutParams = LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT).apply {
                topMargin = context.dp(Theme.SPACE_XS)
            }
            setOnClickListener { onClick() }
        }
    }

    private const val CHECK_DP = 20
}
