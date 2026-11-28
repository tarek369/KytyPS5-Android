package com.kytyps5.android

import android.app.Activity
import android.content.ActivityNotFoundException
import android.content.Intent
import android.content.res.Configuration
import android.net.Uri
import android.os.Bundle
import android.os.Environment
import android.os.Handler
import android.os.Looper
import android.provider.DocumentsContract
import android.provider.Settings
import android.view.KeyEvent
import android.view.MotionEvent
import android.view.View
import android.view.WindowInsets
import android.widget.FrameLayout
import android.widget.Toast
import com.kytyps5.android.diagnostics.CrashDialog
import com.kytyps5.android.diagnostics.CrashReports
import com.kytyps5.android.diagnostics.CrashSentinel
import com.kytyps5.android.diagnostics.DriverCrashGuard
import com.kytyps5.android.diagnostics.DriverRevert
import com.kytyps5.android.diagnostics.LogExport
import com.kytyps5.android.input.OverlayProfileStore
import com.kytyps5.android.library.CoverLoader
import com.kytyps5.android.library.GameOptionActions
import com.kytyps5.android.library.GameOptionsDialog
import com.kytyps5.android.library.GameRoots
import com.kytyps5.android.library.LibraryActions
import com.kytyps5.android.library.LibraryScreen
import com.kytyps5.android.presets.GamePresets
import com.kytyps5.android.settings.SettingsHost
import com.kytyps5.android.settings.SettingsScope
import com.kytyps5.android.settings.SettingsScreen
import com.kytyps5.android.ui.ModalDialog
import com.kytyps5.android.ui.Theme
import com.kytyps5.android.ui.dp
import com.kytyps5.android.ui.nav.NavKey
import com.kytyps5.android.ui.nav.NavStack
import java.io.File
import java.util.concurrent.ExecutorService
import java.util.concurrent.Executors

/**
 * Launcher shell: owns the services, shows the library home or the settings screen, scans the games
 * folder and starts [GameActivity]. The screens themselves live in library/ and settings/.
 */
class MainActivity : Activity(), SettingsHost, LibraryActions, FirstRunActions {

    override val activity: Activity get() = this
    private lateinit var settings: LauncherSettings
    override lateinit var drivers: GpuDriverController
    override lateinit var presets: GamePresets
    override lateinit var layouts: OverlayProfileStore
    private lateinit var launcher: LaunchCoordinator
    private lateinit var covers: CoverLoader
    private lateinit var heroArt: CoverLoader
    private lateinit var crashReports: CrashReports
    private val nav = NavStack()
    private var firstRunShown = false
    private var crashDialog: android.app.Dialog? = null
    private lateinit var library: LibraryScreen
    private lateinit var root: FrameLayout

    private val worker: ExecutorService = Executors.newSingleThreadExecutor()
    private val mainHandler = Handler(Looper.getMainLooper())
    private var scanRequest = 0
    private var games: List<GameEntry> = emptyList()
    private var lastStatus = ""
    private var settingsScreen: SettingsScreen? = null

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        settings = LauncherSettings(this)
        drivers = GpuDriverController(this, settings, worker, { mainHandler.post(it) }, ::showMessage)
        presets = GamePresets(this, settings)
        layouts = OverlayProfileStore(File(filesDir, OverlayProfileStore.DIRECTORY_NAME))
        launcher = LaunchCoordinator(this, settings, drivers, presets)
        covers = CoverLoader(targetPx = dp(Theme.TILE_SELECTED))
        heroArt = CoverLoader(targetPx = HERO_ART_PX)
        crashReports = CrashReports(this)
        nav.push { key -> settingsScreen?.onNav(key) ?: library.onNav(key) }
        root = FrameLayout(this).apply {
            setBackgroundColor(Theme.INK)
            setOnApplyWindowInsetsListener { view, insets ->
                val bars = insets.getInsets(WindowInsets.Type.systemBars())
                view.setPadding(bars.left, bars.top, bars.right, bars.bottom)
                insets
            }
        }
        setContentView(root)
        showLibrary()
        revertCrashingDriver()
        applyDefaultGpuDriver()
    }

    /** A custom driver that failed to start the emulator twice in a row is dropped, and the user is told which. */
    private fun revertCrashingDriver() {
        val revert = DriverCrashGuard(CrashSentinel(filesDir), settings, drivers.store).revertIfCrashing() ?: return
        showRevertDialog(revert)
    }

    private fun showRevertDialog(revert: DriverRevert) {
        ModalDialog.message(
            this,
            "Switched back to the system driver",
            "The GPU driver \"${revert.driverName}\" stopped the emulator during startup ${revert.failedLaunches} times in a row, " +
                "so KytyPS5 turned it off and will use the system driver instead. " +
                "You can select it again under Settings > GPU driver.",
            button = "Got it",
        )
    }

    /** Installs the bundled Turnip on Adreno 8xx on first run (off the main thread: EGL probe + unzip). */
    private fun applyDefaultGpuDriver() {
        val setup = DefaultGpuDriverSetup(this, settings, drivers.store)
        worker.execute {
            val changed = setup.apply() ?: return@execute
            mainHandler.post { showMessage(changed) }
        }
    }

    override fun onResume() {
        super.onResume()
        refreshStorageState()
        if (Environment.isExternalStorageManager()) {
            ensureDefaultGamesFolder()
        } else {
            showMessage("Grant all-files access to scan for games.")
        }
        scanGames()
        settingsScreen?.rebuildPanel()
        showStartupDialogs()
    }

    /** A crash of the last run is reported first; the games-folder prompt only on the very first start. */
    private fun showStartupDialogs() {
        // The game runs in its own process, so a crash or a quit lands here through onResume, not onCreate.
        if (crashDialog?.isShowing == true) return
        val crash = crashReports.findCrash()
        if (crash != null) {
            crashDialog = CrashDialog.show(this, crashReports, crash)
            return
        }
        if (settings.firstRunDone || firstRunShown) return
        firstRunShown = true
        FirstRunDialog.show(this, LauncherSettings.DEFAULT_GAMES_ROOT, Environment.isExternalStorageManager(), this) {
            settings.firstRunDone = true
        }
    }

    override fun useDefaultFolder() {
        settings.gamesRoot = LauncherSettings.DEFAULT_GAMES_ROOT
        ensureDefaultGamesFolder()
        rescanGames()
    }

    override fun onDestroy() {
        worker.shutdownNow()
        covers.shutdown()
        heroArt.shutdown()
        super.onDestroy()
    }

    override fun onConfigurationChanged(newConfig: Configuration) {
        super.onConfigurationChanged(newConfig)
        if (settingsScreen == null) showLibrary()
    }

    /**
     * Back goes through the same controller handlers as B: settings leave the panel, then the tab list,
     * then ask before discarding edits; the library returns to its Games tab and only then lets the system
     * leave the launcher (CapyPS5 behaves the same, github.com/Ghael-V/CapyPS5, GPL-2.0).
     */
    @Deprecated("Back is handled here so the settings screen can ask before discarding edits.")
    override fun onBackPressed() {
        if (!nav.dispatch(NavKey.Back)) super.onBackPressed()
    }

    override fun dispatchKeyEvent(event: KeyEvent): Boolean {
        if (nav.onKey(event)) return true
        // A pad's B never leaves the launcher; only the system Back key does.
        if (event.keyCode == KeyEvent.KEYCODE_BUTTON_B) return true
        return super.dispatchKeyEvent(event)
    }

    override fun dispatchGenericMotionEvent(event: MotionEvent): Boolean =
        nav.onMotion(this, event) || super.dispatchGenericMotionEvent(event)

    // --- screens -----------------------------------------------------------------------------

    private fun showLibrary() {
        library = LibraryScreen(this, covers, heroArt, this)
        root.removeAllViews()
        root.addView(library.root)
        library.setAccessGranted(Environment.isExternalStorageManager())
        library.setStatus(lastStatus)
        if (games.isNotEmpty()) library.setGames(games, settings.lastPlayedPath)
    }

    private fun openScreen(scope: SettingsScope) {
        val screen = SettingsScreen(this, settings, scope) { applied -> closeSettings(applied) }
        settingsScreen = screen
        root.removeAllViews()
        root.addView(screen.root)
    }

    private fun closeSettings(applied: Boolean) {
        settingsScreen = null
        showLibrary()
        if (applied) library.refreshSummary()
    }

    // --- LibraryActions ----------------------------------------------------------------------

    override fun play(game: GameEntry) = launcher.launch(game)
    override fun openGameSettings(game: GameEntry) = openScreen(SettingsScope.Game(game))
    override fun recentPaths(): List<String> = settings.recentPaths

    override fun openGameOptions(game: GameEntry) {
        GameOptionsDialog.show(
            this, game,
            GameOptionActions(
                play = { play(game) },
                settings = { openGameSettings(game) },
                resetLayout = if (layouts.hasGameLayout(game.path)) ({ layouts.deleteGameLayout(game.path) }) else null,
            ),
        )
    }
    override fun openSettings() = openScreen(SettingsScope.Global)
    override fun rescan() = rescanGames()
    override fun grantAccess() = grantAllFilesAccess()

    override fun summaryFor(game: GameEntry): String {
        val options = LaunchOptions.resolve(
            settings.resolution, settings.hudEnabled, settings.touchControlsEnabled,
            settings.gameSettings(game.path), settings.renderScale, settings.gpuTurbo,
        )
        return "${options.resolution.label}, render ${options.renderScale.label}\nGPU driver: ${drivers.summaryFor(game.path, presets.preferredDriverFor(game))}"
    }

    override fun selectionChanged(game: GameEntry) = Unit

    // --- SettingsHost ------------------------------------------------------------------------

    override fun gamesRoot(): String = settings.gamesRoot
    override fun hasAllFilesAccess(): Boolean = Environment.isExternalStorageManager()
    override fun debugSwitches(): String = settings.debugSwitches
    override fun saveDebugSwitches(text: String) {
        settings.debugSwitches = text
    }

    override fun nativeLibraryStatus(): String =
        if (NativeLibrary.isInstalled(this)) "Installed." else "Missing: ${NativeLibrary.FILE_NAME} is not in this build."

    override fun versionName(): String =
        runCatching { packageManager.getPackageInfo(packageName, 0).versionName }.getOrNull() ?: "unknown"

    override fun exportLog() {
        when (val prepared = LogExport.prepare(filesDir)) {
            is LogExport.Prepared.Unavailable -> ModalDialog.message(this, "No log to export", prepared.reason)
            is LogExport.Prepared.Ready -> try {
                startActivity(LogExport.chooser(this, "Export game log"))
            } catch (e: ActivityNotFoundException) {
                ModalDialog.message(this, "Cannot share", "No app on this device can receive the log file.")
            }
        }
    }

    // --- games folder, scanning and storage access ------------------------------------------

    override fun rescanGames() {
        if (!Environment.isExternalStorageManager() && settings.extraGameFolders.isEmpty()) {
            showMessage("Grant all-files access before scanning.")
        }
        scanGames()
    }

    override fun extraGameFolders(): List<String> = settings.extraGameFolders

    override fun removeGameFolder(path: String) {
        settings.extraGameFolders = settings.extraGameFolders - path
        rescanGames()
    }

    override fun appGamesFolder(): String =
        (getExternalFilesDir(null) ?: filesDir).resolve(APP_GAMES_DIR).apply { mkdirs() }.absolutePath

    override fun addGameFolder() = pickFolder(REQUEST_ADD_GAMES_FOLDER)

    private fun ensureDefaultGamesFolder() {
        if (settings.gamesRoot != LauncherSettings.DEFAULT_GAMES_ROOT) return
        val folder = File(LauncherSettings.DEFAULT_GAMES_ROOT)
        if (!folder.isDirectory && !folder.mkdirs()) {
            showMessage("Could not create ${folder.path}; choose a games folder instead.")
        }
    }

    /** System folder picker, opened at the current games folder (or its closest existing parent). */
    override fun chooseGamesFolder() = pickFolder(REQUEST_PICK_GAMES_FOLDER)

    override fun chooseFolder() = chooseGamesFolder()

    private fun pickFolder(requestCode: Int) {
        val intent = Intent(Intent.ACTION_OPEN_DOCUMENT_TREE)
        StoragePaths.nearestExistingFolder(settings.gamesRoot)
            ?.let(StoragePaths::initialUriFor)
            ?.let { intent.putExtra(DocumentsContract.EXTRA_INITIAL_URI, it) }
        try {
            startActivityForResult(intent, requestCode)
        } catch (e: ActivityNotFoundException) {
            showMessage("No folder picker is available on this device.")
        }
    }

    @Deprecated("Platform Activity result API; this launcher has no AndroidX dependency.")
    override fun onActivityResult(requestCode: Int, resultCode: Int, data: Intent?) {
        super.onActivityResult(requestCode, resultCode, data)
        if (requestCode == GpuDriverController.REQUEST_PICK_DRIVER && resultCode == RESULT_OK) {
            data?.data?.let(drivers::onPicked)
            return
        }
        val isFolderRequest = requestCode == REQUEST_PICK_GAMES_FOLDER || requestCode == REQUEST_ADD_GAMES_FOLDER
        if (!isFolderRequest || resultCode != RESULT_OK) return
        val path = data?.data?.let(StoragePaths::treeUriToPath)
        if (path == null) {
            showMessage("Pick a folder on device storage or an SD card (cloud folders can't be used).")
            return
        }
        if (requestCode == REQUEST_ADD_GAMES_FOLDER) settings.extraGameFolders = settings.extraGameFolders + path
        else settings.gamesRoot = path
        rescanGames()
        settingsScreen?.rebuildPanel()
    }

    /** Scans every games folder off the main thread. Only the most recent request may update the list. */
    private fun scanGames() {
        val request = ++scanRequest
        val roots = GameRoots.all(settings.gamesRoot, settings.extraGameFolders, appGamesFolder())
        showMessage("Scanning ${roots.size} folder${if (roots.size == 1) "" else "s"} ...")
        worker.execute {
            val result = GameRoots.merge(roots.map { GameLibrary.scan(it) })
            mainHandler.post {
                if (request == scanRequest && !isFinishing) renderScan(result)
            }
        }
    }

    private fun renderScan(result: ScanResult) {
        games = (result as? ScanResult.Found)?.games.orEmpty()
        library.setGames(games, settings.lastPlayedPath)
        when (result) {
            is ScanResult.Failure -> showMessage(result.message)
            is ScanResult.Found -> showMessage(
                if (result.games.isEmpty()) {
                    "Choose a folder containing game dumps: a folder with sce_sys/param.json, or a .zar or .exfat file."
                } else {
                    "${result.games.size} game${if (result.games.size == 1) "" else "s"}"
                },
            )
        }
    }

    private fun refreshStorageState() {
        library.setAccessGranted(Environment.isExternalStorageManager())
    }

    override fun grantAllFilesAccess() {
        val appScoped = Intent(
            Settings.ACTION_MANAGE_APP_ALL_FILES_ACCESS_PERMISSION,
            Uri.fromParts("package", packageName, null),
        )
        try {
            startActivity(appScoped)
        } catch (e: ActivityNotFoundException) {
            startActivity(Intent(Settings.ACTION_MANAGE_ALL_FILES_ACCESS_PERMISSION))
        }
    }

    private fun showMessage(text: String) {
        lastStatus = text
        library.setStatus(text)
        if (settingsScreen != null) Toast.makeText(this, text, Toast.LENGTH_SHORT).show()
    }

    private companion object {
        const val REQUEST_PICK_GAMES_FOLDER = 1
        const val REQUEST_ADD_GAMES_FOLDER = 3
        const val APP_GAMES_DIR = "games"
        const val HERO_ART_PX = 1280
    }
}
