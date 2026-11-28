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
    /** Option-table values (settings/options): all chosen ones for Global, only overrides for a game. */
    val options: Map<String, String> = emptyMap(),
    /** On-screen controller opacity in percent; global scope only. */
    val controlsOpacity: Int = LauncherSettings.DEFAULT_CONTROLS_OPACITY,
) {
    /** A copy with option [key] set to [value]; null removes the key (a game then follows the global value). */
    fun withOption(key: String, value: String?): SettingsDraft =
        copy(options = if (value == null) options - key else options + (key to value))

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
                options = settings.options,
                controlsOpacity = settings.controlsOpacity,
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
                    options = game.options,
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
                settings.options = options
                settings.controlsOpacity = controlsOpacity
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
                        options = options,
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
