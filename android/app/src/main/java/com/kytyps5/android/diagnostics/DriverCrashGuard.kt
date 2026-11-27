package com.kytyps5.android.diagnostics

import com.kytyps5.android.GpuDriverStore
import com.kytyps5.android.LauncherSettings

/** What the launcher did about a driver that crashed repeatedly; [driverName] is shown to the user. */
data class DriverRevert(val driverName: String, val failedLaunches: Int)

/**
 * Runs when the launcher starts. If the same custom driver failed to bring graphics up
 * [CrashSentinel.MAX_FAILED_LAUNCHES] times in a row, every setting that selects it is reset to
 * the system driver and the sentinel is cleared. A single failure leaves the sentinel in place, so
 * the next failed launch is the second.
 */
class DriverCrashGuard(
    private val sentinel: CrashSentinel,
    private val settings: LauncherSettings,
    private val store: GpuDriverStore,
) {
    fun revertIfCrashing(): DriverRevert? {
        val state = sentinel.read()
        if (!CrashSentinel.shouldRevert(state) || state == null) return null
        val name = store.find(state.driverId)?.label ?: state.driverId
        settings.clearDriverReferences(state.driverId)
        sentinel.clear()
        return DriverRevert(name, state.attempts)
    }
}
