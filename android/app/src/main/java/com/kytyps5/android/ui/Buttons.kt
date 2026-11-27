package com.kytyps5.android.ui

import android.content.Context
import android.view.Gravity
import android.widget.TextView
import com.kytyps5.android.ui.Shapes.asTarget

/** Primary (filled accent), secondary (raised) and quiet (text-only) buttons. */
object Buttons {
    fun primary(context: Context, text: String, onClick: () -> Unit): TextView =
        make(context, text, Theme.ON_ACCENT, Theme.TEXT_OPTION + 1f, onClick).asTarget(
            Shapes.interactive(context, Theme.ACCENT, Theme.ACCENT_PRESSED, Theme.RADIUS_M),
        ).also { it.typeface = Theme.DISPLAY }

    fun secondary(context: Context, text: String, onClick: () -> Unit): TextView =
        make(context, text, Theme.TEXT, Theme.TEXT_OPTION, onClick).asTarget(
            Shapes.interactive(context, Theme.RAISED, Theme.RAISED_PRESSED, Theme.RADIUS_M, Theme.LINE, Theme.BORDER),
        )

    fun danger(context: Context, text: String, onClick: () -> Unit): TextView =
        secondary(context, text, onClick).apply { setTextColor(Theme.DANGER) }

    /** Icon-sized square button for a single glyph. */
    fun icon(context: Context, glyph: String, description: String, onClick: () -> Unit): TextView =
        secondary(context, glyph, onClick).apply {
            contentDescription = description
            minWidth = context.dp(Theme.TARGET_MIN)
            textSize = Theme.TEXT_TITLE
        }

    private fun make(context: Context, text: String, color: Int, sizeSp: Float, onClick: () -> Unit) = TextView(context).apply {
        this.text = text
        textSize = sizeSp
        setTextColor(color)
        typeface = Theme.BODY_MEDIUM
        isAllCaps = false
        gravity = Gravity.CENTER
        minHeight = context.dp(Theme.TARGET_MIN)
        minWidth = context.dp(Theme.TARGET_MIN * 2)
        setPadding(context.dp(Theme.SPACE_L), 0, context.dp(Theme.SPACE_L), 0)
        setOnClickListener { onClick() }
    }
}
