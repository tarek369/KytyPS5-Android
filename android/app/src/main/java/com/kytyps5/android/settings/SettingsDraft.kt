package com.kytyps5.android.settings

import com.kytyps5.android.GameEntry
import com.kytyps5.android.LauncherSettings
import com.kytyps5.android.RenderScale
import com.kytyps5.android.Resolution
import com.kytyps5.android.library.EnvVars
import com.kytyps5.android.library.GameSettings
import com.kytyps5.android.presets.GamePresets

/** What a settings screen edits: the launcher-wide defaults, or one game's overrides. */
sealed interface SettingsScope {
    data object Global : SettingsScope
    data class Game(val game: GameEntry) : SettingsScope
}

/**
 * Edits staged by the settings screen until APPLY. For [SettingsScope.Global] every value is
 * non-null; for a game, null means "follow the global setting". Immutable: change with [copy].
 */
data class SettingsDraft(
    val resolution: Resolution?,
    val renderScale: RenderScale?,
    val gpuTurbo: Boolean?,
    val hud: Boolean?,
    val touchControls: Boolean?,
    /** Driver id; "" is the system driver. Null (game scope) follows the global driver. */
    val driverId: String?,
    /** Per-game environment variables, one KEY=VALUE per line (game scope only). */
    val envText: String = "",
    val presetIds: Set<String> = emptySet(),
) {
    /** Problems that block APPLY, one message each. */
    fun errors(): List<String> = EnvVars.parse(envText).errors

    companion object {
        fun defaults(scope: SettingsScope): SettingsDraft = when (scope) {
            SettingsScope.Global -> SettingsDraft(
                resolution = Resolution.HD_720,
                renderScale = RenderScale.NATIVE,
                gpuTurbo = LauncherSettings.DEFAULT_GPU_TURBO,
                hud = false,
                touchControls = true,
                driverId = LauncherSettings.SYSTEM_DRIVER,
            )
            is SettingsScope.Game -> SettingsDraft(null, null, null, null, null, null)
        }

        fun load(scope: SettingsScope, settings: LauncherSettings, presets: GamePresets): SettingsDraft = when (scope) {
            SettingsScope.Global -> SettingsDraft(
                resolution = settings.resolution,
                renderScale = settings.renderScale,
                gpuTurbo = settings.gpuTurbo,
                hud = settings.hudEnabled,
                touchControls = settings.touchControlsEnabled,
                driverId = settings.gpuDriverId,
            )
            is SettingsScope.Game -> {
                val game = settings.gameSettings(scope.game.path)
                SettingsDraft(
                    resolution = game.resolution,
                    renderScale = game.renderScale,
                    gpuTurbo = game.gpuTurbo,
                    hud = game.hud,
                    touchControls = game.touchControls,
                    driverId = settings.gameGpuDriverOverride(scope.game.path),
                    envText = EnvVars.format(game.envVars),
                    presetIds = presets.titleIdFor(scope.game)?.let { presets.enabledIds(it) }.orEmpty(),
                )
            }
        }
    }

    /** Writes the draft. Call only when [errors] is empty. */
    fun save(scope: SettingsScope, settings: LauncherSettings, presets: GamePresets) {
        when (scope) {
            SettingsScope.Global -> {
                resolution?.let { settings.resolution = it }
                renderScale?.let { settings.renderScale = it }
                gpuTurbo?.let { settings.gpuTurbo = it }
                hud?.let { settings.hudEnabled = it }
                touchControls?.let { settings.touchControlsEnabled = it }
                driverId?.let { settings.gpuDriverId = it }
            }
            is SettingsScope.Game -> {
                val path = scope.game.path
                settings.setGameSettings(
                    path,
                    GameSettings(
                        resolution = resolution,
                        envVars = EnvVars.parse(envText).vars,
                        hud = hud,
                        touchControls = touchControls,
                        renderScale = renderScale,
                        gpuTurbo = gpuTurbo,
                    ),
                )
                settings.setGameGpuDriverOverride(path, driverId)
                presets.titleIdFor(scope.game)?.let { titleId ->
                    // Untouched default-on choices stay "never configured" so they keep following the defaults.
                    if (presetIds != presets.enabledIds(titleId)) presets.setEnabled(titleId, presetIds)
                }
            }
        }
    }
}
