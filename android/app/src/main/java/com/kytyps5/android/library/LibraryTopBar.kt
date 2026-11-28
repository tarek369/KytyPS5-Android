package com.kytyps5.android.library

import android.content.Context
import android.graphics.Color
import android.graphics.Typeface
import android.text.Spannable
import android.text.SpannableString
import android.text.style.ForegroundColorSpan
import android.view.Gravity
import android.view.InputDevice
import android.view.View
import android.view.ViewGroup
import android.widget.ImageView
import android.widget.LinearLayout
import android.widget.TextClock
import android.widget.TextView
import com.kytyps5.android.R
import com.kytyps5.android.ui.Icons
import com.kytyps5.android.ui.Shapes
import com.kytyps5.android.ui.Shapes.asTarget
import com.kytyps5.android.ui.Theme
import com.kytyps5.android.ui.dp

/**
 * CapyPS5's top bar: the app mark and name, text tabs (selected white, others grey), then round icon
 * buttons (add folder, rescan, settings), a controller indicator and the clock. On narrow screens the
 * name, indicator and clock are dropped so the tabs and buttons fit.
 */
class LibraryTopBar(
    private val context: Context,
    private val wide: Boolean,
    private val tabs: List<String>,
    private val onTab: (Int) -> Unit,
    onAdd: () -> Unit,
    onRescan: () -> Unit,
    onSettings: () -> Unit,
) {
    private val tabViews = tabs.mapIndexed { index, title -> tabView(index, title) }
    private val gamepad = Icons.view(context, R.drawable.ic_gamepad, Theme.TEXT_FAINT, ICON_DP)

    val root: View = LinearLayout(context).apply {
        gravity = Gravity.CENTER_VERTICAL
        addView(ImageView(context).apply {
            setImageResource(R.mipmap.ic_launcher)
            contentDescription = context.getString(R.string.app_name)
        }, LinearLayout.LayoutParams(context.dp(LOGO_DP), context.dp(LOGO_DP)))
        if (wide) addView(wordmark(), LinearLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT).apply {
            marginStart = context.dp(Theme.SPACE_S)
            marginEnd = context.dp(WORDMARK_GAP)
        })
        tabViews.forEach { addView(it, LinearLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT).apply {
            marginStart = context.dp(if (wide) 0 else Theme.SPACE_S)
            marginEnd = context.dp(if (wide) TAB_GAP else Theme.SPACE_XS)
        }) }
        addView(View(context), LinearLayout.LayoutParams(0, 1, 1f))
        addView(topIcon(R.drawable.ic_add, "Choose games folder", onAdd))
        addView(topIcon(R.drawable.ic_refresh, "Rescan games", onRescan))
        addView(topIcon(R.drawable.ic_settings, "Settings", onSettings))
        if (wide) {
            addView(gamepad.apply { setPadding(context.dp(10), 0, context.dp(10), 0) }, LinearLayout.LayoutParams(context.dp(ICON_DP + 20), context.dp(ICON_DP)))
            addView(clock())
        }
    }

    /** Highlights tab [index]: white for the selected one, grey for the others. */
    fun setActive(index: Int) {
        tabViews.forEachIndexed { i, view ->
            view.setTextColor(if (i == index) Theme.TEXT else Theme.TEXT_FAINT)
            // Signature: a small teal star marks the selected tab.
            if (i == index) Icons.start(view, R.drawable.ic_sparkle, Theme.ACCENT, TAB_STAR_DP, Theme.SPACE_XS + 2)
            else view.setCompoundDrawablesRelative(null, null, null, null)
        }
    }

    /** Lights the controller icon when a gamepad is connected. */
    fun refreshGamepad() {
        gamepad.setColorFilter(if (hasGamepad()) Theme.TEXT else Theme.TEXT_FAINT)
    }

    private fun wordmark() = TextView(context).apply {
        val name = context.getString(R.string.app_name)
        val split = name.length / 2
        text = SpannableString(name).apply {
            setSpan(ForegroundColorSpan(Theme.TEXT), 0, split, Spannable.SPAN_EXCLUSIVE_EXCLUSIVE)
            setSpan(ForegroundColorSpan(Theme.ACCENT), split, name.length, Spannable.SPAN_EXCLUSIVE_EXCLUSIVE)
        }
        textSize = Theme.TEXT_TITLE
        typeface = Typeface.create(Theme.DISPLAY, Typeface.BOLD)
        includeFontPadding = false
    }

    private fun tabView(index: Int, title: String) = TextView(context).apply {
        text = title
        textSize = if (wide) Theme.TEXT_TITLE else TAB_COMPACT_SP
        typeface = Theme.SEMIBOLD
        gravity = Gravity.CENTER
        minHeight = context.dp(Theme.TARGET_MIN)
        setPadding(context.dp(Theme.SPACE_S), 0, context.dp(Theme.SPACE_S), 0)
        setOnClickListener { onTab(index) }
    }.asTarget(Shapes.interactive(context, Color.TRANSPARENT, Theme.CHIP, Theme.RADIUS_PILL))

    private fun topIcon(res: Int, description: String, onClick: () -> Unit): View = ImageView(context).apply {
        setImageResource(res)
        setColorFilter(Theme.TEXT)
        scaleType = ImageView.ScaleType.CENTER
        contentDescription = description
        val pad = context.dp((Theme.TARGET_MIN - ICON_DP) / 2)
        setPadding(pad, pad, pad, pad)
        setOnClickListener { onClick() }
    }.asTarget(Shapes.interactive(context, Color.TRANSPARENT, Theme.CHIP, Theme.RADIUS_PILL)).also {
        it.layoutParams = LinearLayout.LayoutParams(context.dp(Theme.TARGET_MIN), context.dp(Theme.TARGET_MIN))
    }

    private fun clock() = TextClock(context).apply {
        format24Hour = "HH:mm"
        format12Hour = "HH:mm"
        textSize = Theme.TEXT_OPTION
        typeface = Theme.SEMIBOLD
        setTextColor(Theme.TEXT_DIM)
        setPadding(context.dp(Theme.SPACE_S), 0, 0, 0)
    }

    private fun hasGamepad(): Boolean = InputDevice.getDeviceIds().any { id ->
        val device = InputDevice.getDevice(id) ?: return@any false
        !device.isVirtual && device.supportsSource(InputDevice.SOURCE_GAMEPAD)
    }

    private companion object {
        const val ICON_DP = 22
        const val TAB_STAR_DP = 14
        const val LOGO_DP = 36
        const val WORDMARK_GAP = 24
        const val TAB_GAP = 14
        const val TAB_COMPACT_SP = 16f
    }
}
