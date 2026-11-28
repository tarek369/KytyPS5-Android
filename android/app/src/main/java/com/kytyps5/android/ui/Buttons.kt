package com.kytyps5.android.ui

import android.content.Context
import android.graphics.Color
import android.view.Gravity
import android.widget.TextView
import com.kytyps5.android.R
import com.kytyps5.android.ui.Shapes.asTarget

/**
 * Pill buttons, after CapyPS5: [primary] is the blue accent pill (Save log), [play] the white pill with
 * dark text (Play), [secondary] the translucent grey pill (Close) and [icon] a round translucent button.
 */
object Buttons {
    fun primary(context: Context, text: String, onClick: () -> Unit): TextView =
        make(context, text, Theme.ON_ACCENT, onClick).asTarget(
            Shapes.interactive(context, Theme.ACCENT, Theme.ACCENT_PRESSED, Theme.RADIUS_PILL),
        )

    /** White pill with black text and a play triangle: the library's main action. */
    fun play(context: Context, text: String, onClick: () -> Unit): TextView =
        make(context, text, Color.BLACK, onClick).apply {
            Icons.start(this, R.drawable.ic_play, Color.BLACK, ICON_DP, Theme.SPACE_XS + 2)
            setPadding(context.dp(PLAY_PAD), 0, context.dp(PLAY_PAD), 0)
        }.asTarget(
            Shapes.interactive(context, Color.WHITE, PLAY_PRESSED, Theme.RADIUS_PILL, ringColor = Theme.ACCENT, ringDp = Theme.TILE_BORDER),
        )

    fun secondary(context: Context, text: String, onClick: () -> Unit): TextView =
        make(context, text, Theme.TEXT, onClick).asTarget(
            Shapes.interactive(context, Theme.CHIP, Theme.CHIP_PRESSED, Theme.RADIUS_PILL),
        )

    fun danger(context: Context, text: String, onClick: () -> Unit): TextView =
        secondary(context, text, onClick).apply { setTextColor(Theme.DANGER) }

    /** Round translucent button with a vector icon (the library's ••• button). */
    fun icon(context: Context, iconRes: Int, description: String, onClick: () -> Unit): TextView =
        TextView(context).apply {
            contentDescription = description
            gravity = Gravity.CENTER
            minHeight = context.dp(Theme.TARGET_MIN)
            minWidth = context.dp(Theme.TARGET_MIN)
            Icons.start(this, iconRes, Theme.TEXT, ICON_DP, 0)
            setPadding(context.dp(Theme.SPACE_M - 2), 0, context.dp(Theme.SPACE_M - 2), 0)
            setOnClickListener { onClick() }
        }.asTarget(Shapes.interactive(context, Theme.CHIP, Theme.CHIP_PRESSED, Theme.RADIUS_PILL))

    private fun make(context: Context, text: String, color: Int, onClick: () -> Unit) = TextView(context).apply {
        this.text = text
        textSize = Theme.TEXT_OPTION
        setTextColor(color)
        typeface = Theme.SEMIBOLD
        isAllCaps = false
        gravity = Gravity.CENTER
        minHeight = context.dp(Theme.TARGET_MIN)
        minWidth = context.dp(Theme.TARGET_MIN * 2)
        setPadding(context.dp(Theme.SPACE_L), 0, context.dp(Theme.SPACE_L), 0)
        setOnClickListener { onClick() }
    }

    private const val ICON_DP = 20
    private const val PLAY_PAD = 28
    private val PLAY_PRESSED = Color.parseColor("#D9DDE6")
}
