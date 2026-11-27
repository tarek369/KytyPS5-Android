package com.kytyps5.android.diagnostics

import android.util.Log

/**
 * "Graphics are up" signal that clears the [CrashSentinel]. GameActivity installs the sentinel and
 * fires [onFrameTitle] from the emulator's window title (it only carries "frame:" once the device
 * and swapchain exist). Native code may also call [onGraphicsInitialised] directly through JNI:
 * `com/kytyps5/android/diagnostics/GraphicsInitSignal.onGraphicsInitialised()V` (static).
 */
object GraphicsInitSignal {
    private const val TAG = "KytyGraphics"
    private const val FRAME_MARKER = "frame:"

    @Volatile
    private var sentinel: CrashSentinel? = null

    @Synchronized
    fun install(target: CrashSentinel) {
        sentinel = target
    }

    fun onFrameTitle(title: CharSequence?) {
        if (title != null && sentinel != null && title.contains(FRAME_MARKER)) onGraphicsInitialised()
    }

    @JvmStatic
    @Synchronized
    fun onGraphicsInitialised() {
        val armed = sentinel ?: return
        sentinel = null
        armed.clear()
        Log.i(TAG, "graphics initialised; crash sentinel cleared")
    }
}
