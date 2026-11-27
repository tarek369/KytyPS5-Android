package com.kytyps5.android.ui

import android.content.Context
import android.graphics.drawable.Drawable
import android.graphics.drawable.GradientDrawable
import android.graphics.drawable.StateListDrawable
import android.view.View

/** Rounded backgrounds with the launcher's focus treatment (a bright ring, visible from across a room). */
object Shapes {
    fun rounded(context: Context, fill: Int, radiusDp: Int, strokeColor: Int = 0, strokeDp: Int = 0): GradientDrawable =
        GradientDrawable().apply {
            setColor(fill)
            cornerRadius = context.dp(radiusDp).toFloat()
            if (strokeDp > 0) setStroke(context.dp(strokeDp), strokeColor)
        }

    /** Resting, pressed and focused states of one surface. Focus draws the ring; pressed lightens. */
    fun interactive(
        context: Context,
        fill: Int,
        pressedFill: Int,
        radiusDp: Int,
        restStroke: Int = 0,
        restStrokeDp: Int = 0,
        selected: Boolean = false,
    ): Drawable = StateListDrawable().apply {
        val ring = rounded(context, pressedFill, radiusDp, Theme.FOCUS_RING, Theme.FOCUS_BORDER)
        addState(intArrayOf(android.R.attr.state_focused), ring)
        addState(intArrayOf(android.R.attr.state_pressed), rounded(context, pressedFill, radiusDp, restStroke, restStrokeDp))
        val rest = if (selected) rounded(context, fill, radiusDp, Theme.ACCENT, Theme.FOCUS_BORDER - 1)
        else rounded(context, fill, radiusDp, restStroke, restStrokeDp)
        addState(intArrayOf(), rest)
        setEnterFadeDuration(0)
        setExitFadeDuration(Theme.PRESS_MS.toInt())
    }

    /** Makes [view] a D-pad / touch target with the standard surface. */
    fun <V : View> V.asTarget(background: Drawable): V = apply {
        isFocusable = true
        isClickable = true
        this.background = background
        defaultFocusHighlightEnabled = false
    }
}
