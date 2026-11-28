package com.kytyps5.android.ui

import android.view.KeyEvent
import com.kytyps5.android.ui.nav.NavKey
import com.kytyps5.android.ui.nav.NavKeys
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

class NavKeysTest {
    @Test
    fun padButtonsMapLikeCapyPs5() {
        assertEquals(NavKey.Confirm, NavKeys.fromKeyCode(KeyEvent.KEYCODE_BUTTON_A))
        assertEquals(NavKey.Back, NavKeys.fromKeyCode(KeyEvent.KEYCODE_BUTTON_B))
        assertEquals(NavKey.Back, NavKeys.fromKeyCode(KeyEvent.KEYCODE_BACK))
        assertEquals(NavKey.Menu, NavKeys.fromKeyCode(KeyEvent.KEYCODE_BUTTON_START))
        assertEquals(NavKey.Menu, NavKeys.fromKeyCode(KeyEvent.KEYCODE_BUTTON_MODE))
        assertEquals(NavKey.Secondary, NavKeys.fromKeyCode(KeyEvent.KEYCODE_BUTTON_Y))
        assertEquals(NavKey.TabLeft, NavKeys.fromKeyCode(KeyEvent.KEYCODE_BUTTON_L1))
        assertEquals(NavKey.TabRight, NavKeys.fromKeyCode(KeyEvent.KEYCODE_BUTTON_R1))
        assertNull(NavKeys.fromKeyCode(KeyEvent.KEYCODE_BUTTON_X))
    }

    @Test
    fun hatBeatsStickAndDeadZonesGiveNothing() {
        assertEquals(NavKey.Left, NavKeys.fromAxes(-1f, 0f, 0.9f, 0f))
        assertEquals(NavKey.Down, NavKeys.fromAxes(0f, 0f, 0.1f, 0.8f))
        assertEquals(NavKey.Right, NavKeys.fromAxes(0f, 0f, 0.7f, 0.9f))
        assertNull(NavKeys.fromAxes(0f, 0f, 0.3f, -0.3f))
    }

    @Test
    fun heldKeysRepeatEveryThirdEvent() {
        assertTrue(NavKeys.passesRepeat(0))
        assertFalse(NavKeys.passesRepeat(1))
        assertTrue(NavKeys.passesRepeat(3))
    }
}
