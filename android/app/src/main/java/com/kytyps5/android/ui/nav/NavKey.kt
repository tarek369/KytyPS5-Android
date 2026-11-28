package com.kytyps5.android.ui.nav

import android.view.KeyEvent

/**
 * Controller and keyboard actions that drive the launcher without touch.
 * Adapted from CapyPS5 (github.com/Ghael-V/CapyPS5, GPL-2.0): same key mapping, B/system Back =
 * Back, Start/Menu/Guide = Menu, Y = Secondary, L1/R1 = tabs.
 */
enum class NavKey { Up, Down, Left, Right, Confirm, Back, Menu, Secondary, TabLeft, TabRight }

object NavKeys {
    fun fromKeyCode(keyCode: Int): NavKey? = when (keyCode) {
        KeyEvent.KEYCODE_DPAD_UP -> NavKey.Up
        KeyEvent.KEYCODE_DPAD_DOWN -> NavKey.Down
        KeyEvent.KEYCODE_DPAD_LEFT -> NavKey.Left
        KeyEvent.KEYCODE_DPAD_RIGHT -> NavKey.Right
        KeyEvent.KEYCODE_BUTTON_A, KeyEvent.KEYCODE_ENTER, KeyEvent.KEYCODE_DPAD_CENTER -> NavKey.Confirm
        KeyEvent.KEYCODE_BUTTON_B, KeyEvent.KEYCODE_BACK, KeyEvent.KEYCODE_ESCAPE -> NavKey.Back
        KeyEvent.KEYCODE_BUTTON_START, KeyEvent.KEYCODE_MENU, KeyEvent.KEYCODE_BUTTON_MODE -> NavKey.Menu
        KeyEvent.KEYCODE_BUTTON_Y -> NavKey.Secondary
        KeyEvent.KEYCODE_BUTTON_L1 -> NavKey.TabLeft
        KeyEvent.KEYCODE_BUTTON_R1 -> NavKey.TabRight
        else -> null
    }

    /** Stick deflection beyond which the left stick or hat acts as a D-pad press. */
    const val STICK_THRESHOLD = 0.6f
    const val HAT_THRESHOLD = 0.5f

    /** The hat wins over the left stick; one direction per deflection, horizontal before vertical. */
    fun fromAxes(hatX: Float, hatY: Float, lx: Float, ly: Float): NavKey? {
        val x = if (kotlin.math.abs(hatX) > HAT_THRESHOLD) hatX else lx
        val y = if (kotlin.math.abs(hatY) > HAT_THRESHOLD) hatY else ly
        return when {
            x < -STICK_THRESHOLD -> NavKey.Left
            x > STICK_THRESHOLD -> NavKey.Right
            y < -STICK_THRESHOLD -> NavKey.Up
            y > STICK_THRESHOLD -> NavKey.Down
            else -> null
        }
    }

    /** Auto-repeat of a held nav key: every third repeat, as CapyPS5 does. */
    fun passesRepeat(repeatCount: Int): Boolean = repeatCount % REPEAT_DIVISOR == 0

    private const val REPEAT_DIVISOR = 3
}
