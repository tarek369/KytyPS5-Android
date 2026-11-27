package com.kytyps5.android.ui

import android.content.Context
import android.graphics.Color
import android.graphics.Typeface

/**
 * Visual system of the launcher: a night-console palette (ink blue-black surfaces, one cool teal
 * accent, amber for caution) and a condensed-sans / plain-sans type pair. Every colour, size and
 * spacing used by the launcher UI is defined here.
 */
object Theme {
    // Surfaces, darkest to lightest.
    val INK = Color.parseColor("#0A0D13")
    val PANEL = Color.parseColor("#111621")
    val RAISED = Color.parseColor("#182030")
    val RAISED_PRESSED = Color.parseColor("#223049")
    val LINE = Color.parseColor("#27324A")

    // Text.
    val TEXT = Color.parseColor("#EAEEF6")
    val TEXT_DIM = Color.parseColor("#9AA6BC")
    val TEXT_FAINT = Color.parseColor("#66728A")

    // Accent (selection, primary action, focus) and status colours.
    val ACCENT = Color.parseColor("#45D8BE")
    val ACCENT_PRESSED = Color.parseColor("#2FB59E")
    val ON_ACCENT = Color.parseColor("#04120F")
    val FOCUS_RING = Color.parseColor("#F4FBFF")
    val CAUTION = Color.parseColor("#F2B54A")
    val DANGER = Color.parseColor("#FF7070")
    val SCRIM = Color.parseColor("#B2000000")

    // Spacing (dp).
    const val SPACE_XS = 4
    const val SPACE_S = 8
    const val SPACE_M = 16
    const val SPACE_L = 24
    const val SPACE_XL = 40

    // Shape and sizing (dp).
    const val RADIUS_S = 10
    const val RADIUS_M = 16
    const val RADIUS_L = 22
    const val BORDER = 1
    const val FOCUS_BORDER = 3
    const val TARGET_MIN = 56
    const val RAIL_WIDTH = 248
    const val HERO_COVER = 300
    const val CARD_COVER = 168
    const val WIDE_LAYOUT_DP = 720
    const val PANEL_MAX_WIDTH = 760

    // Type scale (sp).
    const val TEXT_DISPLAY = 34f
    const val TEXT_TITLE = 22f
    const val TEXT_SECTION = 13f
    const val TEXT_OPTION = 15f
    const val TEXT_BODY = 16f
    const val TEXT_CAPTION = 13f
    const val TRACKING_CAPS = 0.08f
    const val TRACKING_DISPLAY = -0.01f

    // Motion (ms): one quick state change, nothing decorative.
    const val PRESS_MS = 90L

    /** Condensed face for titles and option names. */
    val DISPLAY: Typeface = Typeface.create("sans-serif-condensed", Typeface.BOLD)
    val LABEL: Typeface = Typeface.create("sans-serif-condensed", Typeface.NORMAL)
    val BODY: Typeface = Typeface.create("sans-serif", Typeface.NORMAL)
    val BODY_MEDIUM: Typeface = Typeface.create("sans-serif-medium", Typeface.NORMAL)
    val MONO: Typeface = Typeface.MONOSPACE
}

/** dp to px for the current display. */
fun Context.dp(value: Int): Int = (value * resources.displayMetrics.density).toInt()

/** Layout width class used to choose between the tablet split view and the stacked phone layout. */
fun Context.isWide(): Boolean = resources.configuration.screenWidthDp >= Theme.WIDE_LAYOUT_DP
