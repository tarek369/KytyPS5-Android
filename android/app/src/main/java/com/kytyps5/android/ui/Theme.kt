package com.kytyps5.android.ui

import android.content.Context
import android.graphics.Color
import android.graphics.Typeface

/**
 * Visual system of the launcher. Colours, type scale, radii and spacing are adapted from CapyPS5's
 * Compose theme (github.com/Ghael-V/CapyPS5, GPL-2.0): near-black blue surfaces, white text with a
 * grey hierarchy, one accent (KytyPS5 teal, from the app icon star), pill buttons and soft 12 dp cards. Every colour, size and
 * spacing used by the launcher UI is defined here.
 */
object Theme {
    // Surfaces, darkest to lightest.
    val INK = Color.parseColor("#060B14")
    val PANEL = Color.parseColor("#0F1620")
    val RAISED = Color.parseColor("#172030")
    val RAISED_PRESSED = Color.parseColor("#22304A")
    /** Hairline outline: white at 13 %. */
    val LINE = Color.parseColor("#22FFFFFF")
    /** Translucent chip / secondary button fill: white at 20 %. */
    val CHIP = Color.parseColor("#33FFFFFF")
    val CHIP_PRESSED = Color.parseColor("#4DFFFFFF")
    /** Dialog card. */
    val DIALOG = Color.parseColor("#151821")

    // Text.
    val TEXT = Color.parseColor("#F1F3F7")
    val TEXT_DIM = Color.parseColor("#9AA3B5")
    val TEXT_FAINT = Color.parseColor("#5E6778")

    // Accent (selection, primary action, focus) and status colours.
    val ACCENT = Color.parseColor("#5FF0D4")
    val ACCENT_PRESSED = Color.parseColor("#3FCDB2")
    val ACCENT_SOFT = Color.parseColor("#335FF0D4")
    val ON_ACCENT = Color.parseColor("#04201B")
    val FOCUS_RING = ACCENT
    val GOOD = Color.parseColor("#4ADE80")
    val CAUTION = Color.parseColor("#FACC15")
    val DANGER = Color.parseColor("#F87171")
    val SCRIM = Color.parseColor("#CC07090E")

    // Spacing (dp).
    const val SPACE_XS = 4
    const val SPACE_S = 8
    const val SPACE_M = 16
    const val SPACE_L = 24
    const val SPACE_XL = 40
    /** Screen edge padding of the library (tablet). */
    const val SCREEN_X = 32
    const val SCREEN_Y = 18

    // Shape and sizing (dp).
    const val RADIUS_S = 10
    const val RADIUS_M = 16
    const val RADIUS_TILE = 20
    const val RADIUS_L = 20
    const val RADIUS_PILL = 100
    const val BORDER = 1
    const val FOCUS_BORDER = 2
    const val TILE_BORDER = 3
    const val TARGET_MIN = 44
    const val RAIL_WIDTH = 260
    const val TILE_SMALL = 88
    const val TILE_SELECTED = 128
    const val TILE_GAP = 14
    const val DIALOG_MAX_WIDTH = 560
    const val WIDE_LAYOUT_DP = 720
    const val PANEL_MAX_WIDTH = 760

    // Type scale (sp), CapyPS5's Material 3 scale.
    const val TEXT_DISPLAY = 30f
    const val TEXT_TITLE = 20f
    const val TEXT_OPTION = 15f
    const val TEXT_BODY = 13f
    const val TEXT_CAPTION = 11f
    const val TEXT_SECTION = 10f
    const val TRACKING_CAPS = 0.08f
    const val TRACKING_DISPLAY = 0.01f

    // Motion (ms).
    const val PRESS_MS = 90L
    const val FADE_MS = 220L
    const val TILE_ANIM_MS = 200L

    /** Soft night sky behind the launcher: deep blue at the top fading into the ink surface. */
    fun nightSky(): android.graphics.drawable.GradientDrawable = android.graphics.drawable.GradientDrawable(
        android.graphics.drawable.GradientDrawable.Orientation.TOP_BOTTOM,
        intArrayOf(Color.parseColor("#0E2036"), Color.parseColor("#09111D"), INK),
    )

    /** Platform sans (Roboto), as in CapyPS5's Material typography. */
    val DISPLAY: Typeface = Typeface.create("sans-serif", Typeface.BOLD)
    val SEMIBOLD: Typeface = Typeface.create(Typeface.DEFAULT, 600, false)
    val BODY: Typeface = Typeface.create("sans-serif", Typeface.NORMAL)
    val BODY_MEDIUM: Typeface = SEMIBOLD
    val MONO: Typeface = Typeface.MONOSPACE
}

/** dp to px for the current display. */
fun Context.dp(value: Int): Int = (value * resources.displayMetrics.density).toInt()

/** Layout width class used to choose between the tablet layout and the stacked phone layout. */
fun Context.isWide(): Boolean = resources.configuration.screenWidthDp >= Theme.WIDE_LAYOUT_DP
