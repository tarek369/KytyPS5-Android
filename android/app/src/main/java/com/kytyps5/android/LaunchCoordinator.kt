package com.kytyps5.android

import android.app.Activity
import android.content.Intent
import com.kytyps5.android.diagnostics.CrashSentinel
import com.kytyps5.android.diagnostics.DebugSwitches
import com.kytyps5.android.diagnostics.LiveKnobs
import com.kytyps5.android.diagnostics.LiveKnobsFile
import com.kytyps5.android.diagnostics.LogExport
import com.kytyps5.android.diagnostics.RunMarker
import com.kytyps5.android.diagnostics.RunRecord
import com.kytyps5.android.library.EnvVar
import com.kytyps5.android.settings.options.DeviceLanguage
import com.kytyps5.android.settings.options.LaunchContext
import com.kytyps5.android.settings.options.OptionValues
import java.io.File
import java.util.Locale
import com.kytyps5.android.presets.GamePresets

/** Builds the launch intent for a game from the settings and starts [GameActivity]. */
class LaunchCoordinator(
    private val activity: Activity,
    private val settings: LauncherSettings,
    private val drivers: GpuDriverController,
    private val presets: GamePresets,
) {
    fun launch(game: GameEntry) {
        val gameSettings = settings.gameSettings(game.path)
        val options = LaunchOptions.resolve(
            globalResolution = settings.resolution,
            globalHud = settings.hudEnabled,
            globalTouch = settings.touchControlsEnabled,
            game = gameSettings,
            globalRenderScale = settings.renderScale,
            globalGpuTurbo = settings.gpuTurbo,
            isUnreal = game.isUnreal,
            unrealScale = OptionValues.unrealScale(settings.options, gameSettings.options),
        )
        val driver = drivers.driverFor(game.path, presets.preferredDriverFor(game))
        armCrashSentinel(driver, game)
        val effect = OptionValues.launchEffect(
            settings.options, gameSettings.options,
            LaunchContext(game.isUnreal, DeviceLanguage.consoleId(Locale.getDefault())),
        )
        val args = LaunchArgs.forGame(
            game.path, options.resolution, driver?.directory?.absolutePath, options.renderScale, options.gpuTurbo,
        ) + effect.args
        // KYTY_LIVE_KNOBS=1 lets the pause menu change knobs while the game runs (files/_live.txt, polled once a second).
        val optionEnv = (listOf(LiveKnobs.ENV to "1") + effect.env).map { (key, value) -> EnvVar(key, value) }
        // Option variables are the weakest layer: debug switches and per-game variables win on a clash.
        val env = DebugSwitches.merge(
            DebugSwitches.merge(optionEnv, DebugSwitches.parse(settings.debugSwitches).vars),
            options.env,
        )
        LiveKnobsFile(activity.filesDir).clearManaged()
        beginRun(game, args, env, driver)
        settings.lastPlayedPath = game.path
        activity.startActivity(
            Intent(activity, GameActivity::class.java)
                .putExtra(LaunchArgs.EXTRA_GAME_ARGS, args)
                .putExtra(LaunchArgs.EXTRA_GAME_PATH, game.path)
                .putExtra(LaunchArgs.EXTRA_ENV, env.map { it.toString() }.toTypedArray())
                .putExtra(LaunchArgs.EXTRA_HUD, options.hud)
                .putExtra(LaunchArgs.EXTRA_TOUCH_CONTROLS, options.touchControls)
                .putExtra(LaunchArgs.EXTRA_CONTROLS_OPACITY, settings.controlsOpacity),
        )
    }

    /** Records the run so a crash can be reported at the next launcher start (see [RunMarker]). */
    private fun beginRun(game: GameEntry, args: Array<String>, env: List<EnvVar>, driver: GpuDriver?) {
        val log = File(activity.filesDir, LogExport.SOURCE_NAME)
        RunMarker(activity.filesDir).begin(
            RunRecord(
                gamePath = game.path, title = game.title, startedMs = System.currentTimeMillis(),
                logOffset = if (log.isFile) log.length() else 0L,
                args = args.toList(), env = env.map { it.toString() }, driver = driver?.label.orEmpty(),
            ),
        )
    }

    /** A custom driver launch is marked until graphics come up; a system-driver launch cannot be blamed on a driver. */
    private fun armCrashSentinel(driver: GpuDriver?, game: GameEntry) {
        val sentinel = CrashSentinel(activity.filesDir)
        if (driver != null) sentinel.arm(driver.id, game.path) else sentinel.clear()
    }
}
