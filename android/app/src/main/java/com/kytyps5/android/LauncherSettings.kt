package com.kytyps5.android

import android.content.Context
import com.kytyps5.android.library.GameSettings
import com.kytyps5.android.settings.options.OptionValues

/** Launcher preferences persisted in SharedPreferences. Reads fall back to defaults on any failure. */
class LauncherSettings(context: Context) {
    private val appContext = context.applicationContext

    /**
     * The game runs in its own process (":game"), so the launcher and the game both read and write this
     * file. MODE_MULTI_PROCESS makes every getSharedPreferences call re-read the file when the other
     * process changed it, hence no cached instance: a value changed in the game shows when the launcher resumes.
     */
    @Suppress("DEPRECATION")
    private val prefs: android.content.SharedPreferences
        get() = appContext.getSharedPreferences(PREFS_NAME, Context.MODE_PRIVATE or Context.MODE_MULTI_PROCESS)

    var gamesRoot: String
        get() = prefs.getString(KEY_GAMES_ROOT, DEFAULT_GAMES_ROOT) ?: DEFAULT_GAMES_ROOT
        set(value) {
            prefs.edit().putString(KEY_GAMES_ROOT, value).apply()
        }

    var resolution: Resolution
        get() = Resolution.fromStorage(prefs.getString(KEY_RESOLUTION, null))
        set(value) {
            prefs.edit().putString(KEY_RESOLUTION, value.storageValue).apply()
        }

    /** Internal render scale unless a game overrides it (see [RenderScale]). */
    var renderScale: RenderScale
        get() = RenderScale.fromStorage(prefs.getString(KEY_RENDER_SCALE, null))
        set(value) {
            prefs.edit().putString(KEY_RENDER_SCALE, value.storageValue).apply()
        }

    /** Global GPU driver: an imported driver id from [GpuDriverStore], or "" for the system driver. */
    var gpuDriverId: String
        get() = prefs.getString(KEY_GPU_DRIVER, SYSTEM_DRIVER) ?: SYSTEM_DRIVER
        set(value) {
            prefs.edit().putString(KEY_GPU_DRIVER, value).apply()
        }

    /** Version of the bundled driver whose one-time default setup already ran (0 = never). */
    var bundledDriverVersion: Int
        get() = prefs.getInt(KEY_BUNDLED_DRIVER_VERSION, 0)
        set(value) {
            prefs.edit().putInt(KEY_BUNDLED_DRIVER_VERSION, value).apply()
        }

    /** Show the performance HUD in game unless a game overrides it. */
    var hudEnabled: Boolean
        get() = prefs.getBoolean(KEY_HUD, false)
        set(value) {
            prefs.edit().putBoolean(KEY_HUD, value).apply()
        }

    /** Show the on-screen controller in game unless a game overrides it (hidden while a gamepad is attached). */
    var touchControlsEnabled: Boolean
        get() = prefs.getBoolean(KEY_TOUCH_CONTROLS, true)
        set(value) {
            prefs.edit().putBoolean(KEY_TOUCH_CONTROLS, value).apply()
        }

    /** Max GPU clock (--gpu-turbo) unless a game overrides it: ~1.85x faster GPU work, runs hotter. */
    var gpuTurbo: Boolean
        get() = prefs.getBoolean(KEY_GPU_TURBO, DEFAULT_GPU_TURBO)
        set(value) {
            prefs.edit().putBoolean(KEY_GPU_TURBO, value).apply()
        }

    /** Path of the game last started, selected again when the launcher opens. */
    var lastPlayedPath: String?
        get() = prefs.getString(KEY_LAST_PLAYED, null)
        set(value) {
            prefs.edit().apply { if (value == null) remove(KEY_LAST_PLAYED) else putString(KEY_LAST_PLAYED, value) }.apply()
            if (value != null) recentPaths = listOf(value) + recentPaths
        }

    /** Raw "debug switches" text (KEY=VALUE per line), applied to every game start; see DebugSwitches. */
    var debugSwitches: String
        get() = prefs.getString(KEY_DEBUG_SWITCHES, "") ?: ""
        set(value) {
            prefs.edit().putString(KEY_DEBUG_SWITCHES, value).apply()
        }

    /** Option-table values (settings/options) chosen as global defaults, by option key. */
    var options: Map<String, String>
        get() = try {
            val obj = org.json.JSONObject(prefs.getString(KEY_OPTIONS, "{}") ?: "{}")
            OptionValues.sanitize(obj.keys().asSequence().associateWith { obj.optString(it) })
        } catch (e: org.json.JSONException) {
            emptyMap()
        }
        set(value) {
            prefs.edit().putString(KEY_OPTIONS, org.json.JSONObject(OptionValues.sanitize(value)).toString()).apply()
        }

    /** Opacity of the on-screen controller in percent (20-100). */
    var controlsOpacity: Int
        get() = prefs.getInt(KEY_CONTROLS_OPACITY, DEFAULT_CONTROLS_OPACITY).coerceIn(MIN_CONTROLS_OPACITY, 100)
        set(value) {
            prefs.edit().putInt(KEY_CONTROLS_OPACITY, value.coerceIn(MIN_CONTROLS_OPACITY, 100)).apply()
        }

    /** Extra game folders scanned besides [gamesRoot] (Settings > Game folders). */
    var extraGameFolders: List<String>
        get() = (prefs.getString(KEY_EXTRA_FOLDERS, "") ?: "").split('\n').filter { it.isNotBlank() }
        set(value) {
            prefs.edit().putString(KEY_EXTRA_FOLDERS, value.distinct().joinToString("\n")).apply()
        }

    /**
     * Whether the first-run games folder prompt was answered or dismissed. Users who already chose
     * a games folder before the prompt existed count as done.
     */
    var firstRunDone: Boolean
        get() = prefs.getBoolean(KEY_FIRST_RUN_DONE, false) || prefs.contains(KEY_GAMES_ROOT)
        set(value) {
            prefs.edit().putBoolean(KEY_FIRST_RUN_DONE, value).apply()
        }

    /** Recently played games, newest first (paths), for the "Recently played" tab. */
    var recentPaths: List<String>
        get() = (prefs.getString(KEY_RECENT, "") ?: "").split('\n').filter { it.isNotBlank() }
        set(value) {
            prefs.edit().putString(KEY_RECENT, value.distinct().take(MAX_RECENT).joinToString("\n")).apply()
        }

    fun gameSettings(gamePath: String): GameSettings =
        GameSettings.fromJson(prefs.getString(KEY_GAME_SETTINGS_PREFIX + gamePath, null))

    fun setGameSettings(gamePath: String, settings: GameSettings) {
        val key = KEY_GAME_SETTINGS_PREFIX + gamePath
        prefs.edit().apply { if (settings == GameSettings.DEFAULT) remove(key) else putString(key, settings.toJson()) }.apply()
    }

    /** Per-game GPU driver override (keyed by game path): null follows [gpuDriverId]. */
    fun gameGpuDriverOverride(gamePath: String): String? =
        prefs.getString(KEY_GPU_DRIVER_GAME_PREFIX + gamePath, null)

    fun setGameGpuDriverOverride(gamePath: String, driverId: String?) {
        val key = KEY_GPU_DRIVER_GAME_PREFIX + gamePath
        prefs.edit().apply { if (driverId == null) remove(key) else putString(key, driverId) }.apply()
    }

    /** Resets every global or per-game choice of [driverId] to the system driver (after it kept crashing). */
    fun clearDriverReferences(driverId: String) {
        val editor = prefs.edit()
        if (gpuDriverId == driverId) editor.putString(KEY_GPU_DRIVER, SYSTEM_DRIVER)
        prefs.all
            .filter { (key, value) -> key.startsWith(KEY_GPU_DRIVER_GAME_PREFIX) && value == driverId }
            .keys.forEach { editor.remove(it) }
        editor.apply()
    }

    /**
     * Ids of the shipped config presets (GamePresets) the user saved for a title, or null when the
     * user never saved a choice (default-on presets then apply). An empty set means "all off".
     */
    fun savedPresets(titleId: String): Set<String>? =
        prefs.getStringSet(KEY_GAME_PRESETS_PREFIX + titleId, null)?.toSet()

    fun setEnabledPresets(titleId: String, presetIds: Set<String>) {
        prefs.edit().putStringSet(KEY_GAME_PRESETS_PREFIX + titleId, presetIds.toSet()).apply()
    }

    companion object {
        /** Stored driver id meaning "the device's own Vulkan driver". */
        const val SYSTEM_DRIVER = ""
        const val DEFAULT_GAMES_ROOT = "/sdcard/KytyPS5/games"
        const val DEFAULT_GPU_TURBO = true
        const val DEFAULT_CONTROLS_OPACITY = 100
        const val MIN_CONTROLS_OPACITY = 20
        private const val MAX_RECENT = 24
        private const val KEY_OPTIONS = "launch_options"
        private const val KEY_CONTROLS_OPACITY = "controls_opacity"
        private const val KEY_EXTRA_FOLDERS = "extra_game_folders"
        private const val KEY_FIRST_RUN_DONE = "first_run_done"
        private const val KEY_RECENT = "recent_paths"
        private const val PREFS_NAME = "kytyps5_launcher"
        private const val KEY_GAMES_ROOT = "games_root"
        private const val KEY_RESOLUTION = "resolution"
        private const val KEY_RENDER_SCALE = "render_scale"
        private const val KEY_GPU_DRIVER = "gpu_driver"
        private const val KEY_GPU_DRIVER_GAME_PREFIX = "gpu_driver_game:"
        private const val KEY_BUNDLED_DRIVER_VERSION = "bundled_driver_version"
        private const val KEY_HUD = "hud_enabled"
        private const val KEY_TOUCH_CONTROLS = "touch_controls_enabled"
        private const val KEY_GPU_TURBO = "gpu_turbo"
        private const val KEY_LAST_PLAYED = "last_played"
        private const val KEY_DEBUG_SWITCHES = "debug_switches"
        private const val KEY_GAME_SETTINGS_PREFIX = "game_settings:"
        private const val KEY_GAME_PRESETS_PREFIX = "game_presets:"
    }
}
