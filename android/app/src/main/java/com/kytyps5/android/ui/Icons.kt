package com.kytyps5.android.ui

import android.content.Context
import android.graphics.drawable.Drawable
import android.view.View
import android.widget.ImageView
import android.widget.LinearLayout
import android.widget.TextView

/** Vector icons (res/drawable/ic_*.xml) as tinted views and compound drawables. */
object Icons {
    /** A vector drawable tinted [tint], [sizeDp] square, for compound drawables. */
    fun drawable(context: Context, res: Int, tint: Int, sizeDp: Int): Drawable =
        checkNotNull(context.getDrawable(res)).mutate().apply {
            setTint(tint)
            val px = context.dp(sizeDp)
            setBounds(0, 0, px, px)
        }

    fun view(context: Context, res: Int, tint: Int, sizeDp: Int): ImageView = ImageView(context).apply {
        setImageResource(res)
        setColorFilter(tint)
        scaleType = ImageView.ScaleType.FIT_CENTER
        layoutParams = LinearLayout.LayoutParams(context.dp(sizeDp), context.dp(sizeDp))
        importantForAccessibility = View.IMPORTANT_FOR_ACCESSIBILITY_NO
    }

    /** Puts [res] before the text of [view]. */
    fun start(view: TextView, res: Int, tint: Int, sizeDp: Int, gapDp: Int) {
        view.setCompoundDrawablesRelative(drawable(view.context, res, tint, sizeDp), null, null, null)
        view.compoundDrawablePadding = view.context.dp(gapDp)
    }
}
