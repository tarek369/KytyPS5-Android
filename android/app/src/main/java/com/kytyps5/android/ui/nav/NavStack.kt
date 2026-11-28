package com.kytyps5.android.ui.nav

import android.app.Activity
import android.view.InputDevice
import android.view.KeyEvent
import android.view.MotionEvent
import android.view.View

/**
 * Stack of controller handlers: the screen or dialog on top receives every [NavKey] first; a handler
 * returns true when it used the key, otherwise the platform's own focus navigation handles it
 * (D-pad moves the focus ring, A clicks). Opening a dialog pushes a handler and closing pops it, so
 * Back always closes the innermost layer first, as in CapyPS5 (whose OnNavKey composables stack the
 * same way). Adapted from CapyPS5 (github.com/Ghael-V/CapyPS5, GPL-2.0).
 */
class NavStack {
    private val handlers = ArrayList<(NavKey) -> Boolean>()
    private val heldKeys = HashSet<Int>()
    private var lastStick: NavKey? = null

    val isEmpty: Boolean get() = handlers.isEmpty()

    /** Pushes [handler]; call the returned function to remove it again. */
    fun push(handler: (NavKey) -> Boolean): () -> Unit {
        handlers += handler
        return { handlers.remove(handler) }
    }

    fun dispatch(key: NavKey): Boolean = handlers.lastOrNull()?.invoke(key) ?: false

    /** Handles a key event; true when it was consumed (the matching key-up is consumed too). */
    fun onKey(event: KeyEvent): Boolean {
        val key = NavKeys.fromKeyCode(event.keyCode) ?: return false
        if (event.action == KeyEvent.ACTION_UP) return heldKeys.remove(event.keyCode)
        if (!NavKeys.passesRepeat(event.repeatCount)) return heldKeys.contains(event.keyCode)
        if (dispatch(key)) {
            heldKeys += event.keyCode
            return true
        }
        return false
    }

    /** Left stick and hat act as a D-pad: offered to the handler, then used to move the focus ring. */
    fun onMotion(activity: Activity, event: MotionEvent): Boolean {
        if (!event.isFromSource(InputDevice.SOURCE_CLASS_JOYSTICK)) return false
        val key = NavKeys.fromAxes(
            event.getAxisValue(MotionEvent.AXIS_HAT_X), event.getAxisValue(MotionEvent.AXIS_HAT_Y),
            event.getAxisValue(MotionEvent.AXIS_X), event.getAxisValue(MotionEvent.AXIS_Y),
        )
        if (key != null && key != lastStick && !dispatch(key)) moveFocus(activity.currentFocus, key)
        lastStick = key
        return true
    }

    private fun moveFocus(from: View?, key: NavKey) {
        val direction = when (key) {
            NavKey.Up -> View.FOCUS_UP
            NavKey.Down -> View.FOCUS_DOWN
            NavKey.Left -> View.FOCUS_LEFT
            NavKey.Right -> View.FOCUS_RIGHT
            else -> return
        }
        from?.focusSearch(direction)?.requestFocus(direction)
    }
}
