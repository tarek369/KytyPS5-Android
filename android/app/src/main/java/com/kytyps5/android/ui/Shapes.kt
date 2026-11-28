package com.kytyps5.android.ui

import android.content.Context
import android.graphics.drawable.Drawable
import android.graphics.drawable.GradientDrawable
import android.graphics.drawable.StateListDrawable
import android.view.View

/** Rounded backgrounds with the launcher's focus treatment (a visible ring, readable from across a room). */
object Shapes {
    fun rounded(context: Context, fill: Int, radiusDp: Int, strokeColor: Int = 0, strokeDp: Int = 0): GradientDrawable =
        GradientDrawable().apply {
            setColor(fill)
            cornerRadius = context.dp(radiusDp).toFloat()
            if (strokeDp > 0) setStroke(context.dp(strokeDp), strokeColor)
        }

    /**
     * Resting, pressed and focused states of one surface. Focus draws the ring ([ringColor], white by
     * default, accent for list rows); pressed switches to [pressedFill].
     */
    fun interactive(
        context: Context,
        fill: Int,
        pressedFill: Int,
        radiusDp: Int,
        restStroke: Int = 0,
        restStrokeDp: Int = 0,
        selected: Boolean = false,
        ringColor: Int = Theme.FOCUS_RING,
        ringDp: Int = Theme.FOCUS_BORDER,
    ): Drawable = StateListDrawable().apply {
        addState(intArrayOf(android.R.attr.state_focused), rounded(context, pressedFill, radiusDp, ringColor, ringDp))
        addState(intArrayOf(android.R.attr.state_pressed), rounded(context, pressedFill, radiusDp, restStroke, restStrokeDp))
        val rest = if (selected) rounded(context, fill, radiusDp, Theme.ACCENT, ringDp)
        else rounded(context, fill, radiusDp, restStroke, restStrokeDp)
        addState(intArrayOf(), rest)
        setEnterFadeDuration(0)
        setExitFadeDuration(Theme.PRESS_MS.toInt())
    }

    /** List row surface: card fill, lighter and accent-outlined while focused. */
    fun row(context: Context, fill: Int = Theme.PANEL): Drawable =
        interactive(context, fill, Theme.RAISED, Theme.RADIUS_M, ringColor = Theme.ACCENT, ringDp = Theme.BORDER)

    /** Makes [view] a D-pad / touch target with the standard surface. */
    fun <V : View> V.asTarget(background: Drawable): V = apply {
        isFocusable = true
        isClickable = true
        this.background = background
        defaultFocusHighlightEnabled = false
    }
}
