package com.kytyps5.android

import android.app.Activity
import android.content.Intent
import com.kytyps5.android.diagnostics.CrashSentinel
import com.kytyps5.android.diagnostics.DebugSwitches
import com.kytyps5.android.presets.GamePresets

/** Builds the launch intent for a game from the settings and starts [GameActivity]. */
class LaunchCoordinator(
    private val activity: Activity,
    private val settings: LauncherSettings,
    private val drivers: GpuDriverController,
    private val presets: GamePresets,
) {
    fun launch(game: GameEntry) {
        val options = LaunchOptions.resolve(
            globalResolution = settings.resolution,
            globalHud = settings.hudEnabled,
            globalTouch = settings.touchControlsEnabled,
            game = settings.gameSettings(game.path),
            globalRenderScale = settings.renderScale,
            globalGpuTurbo = settings.gpuTurbo,
        )
        val driver = drivers.driverFor(game.path, presets.preferredDriverFor(game))
        armCrashSentinel(driver, game)
        val args = LaunchArgs.forGame(
            game.path, options.resolution, driver?.directory?.absolutePath, options.renderScale, options.gpuTurbo,
        )
        val env = DebugSwitches.merge(DebugSwitches.parse(settings.debugSwitches).vars, options.env)
        settings.lastPlayedPath = game.path
        activity.startActivity(
            Intent(activity, GameActivity::class.java)
                .putExtra(LaunchArgs.EXTRA_GAME_ARGS, args)
                .putExtra(LaunchArgs.EXTRA_GAME_PATH, game.path)
                .putExtra(LaunchArgs.EXTRA_ENV, env.map { it.toString() }.toTypedArray())
                .putExtra(LaunchArgs.EXTRA_HUD, options.hud)
                .putExtra(LaunchArgs.EXTRA_TOUCH_CONTROLS, options.touchControls),
        )
    }

    /** A custom driver launch is marked until graphics come up; a system-driver launch cannot be blamed on a driver. */
    private fun armCrashSentinel(driver: GpuDriver?, game: GameEntry) {
        val sentinel = CrashSentinel(activity.filesDir)
        if (driver != null) sentinel.arm(driver.id, game.path) else sentinel.clear()
    }
}
