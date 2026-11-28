package com.kytyps5.android

import android.os.Bundle
import android.os.Process
import android.view.InputDevice
import android.view.KeyEvent
import android.view.MotionEvent
import android.view.ViewGroup
import android.view.WindowInsets
import android.view.WindowInsetsController
import android.view.WindowManager
import com.kytyps5.android.diagnostics.CrashSentinel
import com.kytyps5.android.diagnostics.GraphicsInitSignal
import com.kytyps5.android.diagnostics.RunMarker
import com.kytyps5.android.presets.GamePresets
import com.kytyps5.android.presets.PresetLaunchArgs
import com.kytyps5.android.ui.nav.NavStack
import java.io.File
import org.libsdl.app.SDLActivity

/**
 * Fullscreen, landscape host for the emulator. SDL3 owns the surface, input and the
 * native main thread; this class only supplies the library name and command-line arguments.
 */
class GameActivity : SDLActivity() {

    private var overlays: GameOverlays? = null
    private val nav = NavStack()

    /** Pad keys the game currently sees as held, released to it when the pause menu takes the keys. */
    private val heldPadKeys = HashSet<Int>()
    private val comboKeys = HashSet<Int>()

    /** Launch options of the title's presets that are on (set in onCreate, before SDL asks for the arguments). */
    private companion object {
        const val COMBO_SIZE = 2
    }

    private var presetLaunch = PresetLaunchArgs.Plan(emptyList(), emptyList())

    /** SDL loads these in order in onCreate: shared SDL3 first, then the emulator. */
    override fun getLibraries(): Array<String> = arrayOf("SDL3", "main")

    /**
     * Command line for the emulator, placed on the launching Intent by MainActivity. The app's
     * private files directory is passed first as --data-dir so logs, shader dumps and caches land
     * in app storage instead of the (unwritable) process directory. The launch options of the
     * game's presets that are on come last (PresetLaunchArgs).
     */
    override fun getArguments(): Array<String> {
        val launchArgs = intent?.getStringArrayExtra(LaunchArgs.EXTRA_GAME_ARGS) ?: emptyArray()
        return PresetLaunchArgs.apply(arrayOf(LaunchArgs.FLAG_DATA_DIR, filesDir.absolutePath) + launchArgs, presetLaunch)
    }

    /**
     * Runs inside SDL's onCreate before any native call. Throwing here makes SDL show its
     * broken-library dialog instead of crashing, and the message is our own.
     */
    override fun loadLibraries() {
        if (!NativeLibrary.isInstalled(this)) {
            throw UnsatisfiedLinkError(NativeLibrary.MISSING_MESSAGE)
        }
        super.loadLibraries()
    }

    override fun onCreate(savedInstanceState: Bundle?) {
        // Before super.onCreate: SDL loads the emulator (and Mesa reads TU_DEBUG etc.) from there on.
        GraphicsInitSignal.install(CrashSentinel(filesDir))
        GameEnvironment.apply(intent?.getStringArrayExtra(LaunchArgs.EXTRA_ENV))
        // Also before super.onCreate: the game's config presets must be in place when it boots.
        // The path comes from the launch args too, so adb launches (tools/kyrun.sh) get them as well.
        presetLaunch = GamePresets(this, LauncherSettings(this)).prepareLaunch(
            intent?.getStringExtra(LaunchArgs.EXTRA_GAME_PATH)
                ?: intent?.getStringArrayExtra(LaunchArgs.EXTRA_GAME_ARGS)?.let(LaunchArgs::gamePath),
        )
        super.onCreate(savedInstanceState)
        enterImmersiveMode()
        if (!mBrokenLibraries) installOverlays()
    }

    private fun installOverlays() {
        val launch = intent ?: return
        val gamePath = launch.getStringExtra(LaunchArgs.EXTRA_GAME_PATH)
        val settings = LauncherSettings(this)
        val created = GameOverlays(
            activity = this,
            config = GameOverlayConfig(
                gamePath = gamePath,
                title = gamePath?.let { File(it).nameWithoutExtension } ?: "Game",
                touchControls = launch.getBooleanExtra(LaunchArgs.EXTRA_TOUCH_CONTROLS, true),
                hud = launch.getBooleanExtra(LaunchArgs.EXTRA_HUD, false),
                controlsOpacity = launch.getIntExtra(LaunchArgs.EXTRA_CONTROLS_OPACITY, settings.controlsOpacity),
                quit = ::quitGame,
                onMenuChanged = ::onMenuChanged,
            ),
            launcherSettings = settings,
        )
        nav.push { key -> overlays?.onNav(key) ?: false }
        addContentView(
            created.root,
            ViewGroup.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT),
        )
        overlays = created
    }

    /**
     * Pause-menu keys, as in CapyPS5 (github.com/Ghael-V/CapyPS5, GPL-2.0): the system Back key or gesture,
     * the controller Home (guide) button or Select + Start open the menu; Back or Start inside it return to
     * the game. While it is open the menu owns the keys; otherwise they pass to SDL untouched.
     */
    override fun dispatchKeyEvent(event: KeyEvent): Boolean {
        val menu = overlays
        if (menu == null || mBrokenLibraries) return super.dispatchKeyEvent(event)
        if (menu.isMenuOpen) return nav.onKey(event) || super.dispatchKeyEvent(event)
        return handleGameKey(menu, event) || super.dispatchKeyEvent(event)
    }

    private fun handleGameKey(menu: GameOverlays, event: KeyEvent): Boolean {
        val down = event.action == KeyEvent.ACTION_DOWN
        val fromPad = event.isFromSource(InputDevice.SOURCE_GAMEPAD) || event.isFromSource(InputDevice.SOURCE_JOYSTICK)
        when {
            event.keyCode == KeyEvent.KEYCODE_BUTTON_MODE -> {
                if (down && event.repeatCount == 0) menu.openMenu()
                return true
            }
            event.keyCode == KeyEvent.KEYCODE_BACK && !fromPad -> {
                if (down && event.repeatCount == 0) menu.onBack()
                return true
            }
        }
        if (!fromPad) return false
        if (down) heldPadKeys += event.keyCode else heldPadKeys -= event.keyCode
        if (event.keyCode == KeyEvent.KEYCODE_BUTTON_SELECT || event.keyCode == KeyEvent.KEYCODE_BUTTON_START) {
            if (down) comboKeys += event.keyCode else comboKeys -= event.keyCode
            if (down && comboKeys.size == COMBO_SIZE) {
                comboKeys.clear()
                menu.openMenu()
                return true
            }
        }
        return false
    }

    /** The menu took (or gave back) the keys: the game must not be left with buttons stuck down. */
    private fun onMenuChanged(open: Boolean) {
        if (open) {
            heldPadKeys.toList().forEach { code ->
                super.dispatchKeyEvent(KeyEvent(KeyEvent.ACTION_UP, code).apply { source = InputDevice.SOURCE_GAMEPAD })
            }
            heldPadKeys.clear()
            comboKeys.clear()
        } else {
            mSurface?.requestFocus()
        }
    }

    @Deprecated("The system Back gesture opens the pause menu instead of leaving the game.")
    override fun onBackPressed() {
        overlays?.onBack() ?: super.onBackPressed()
    }

    override fun dispatchGenericMotionEvent(event: MotionEvent): Boolean {
        val menu = overlays
        if (menu != null && menu.isMenuOpen && nav.onMotion(this, event)) return true
        return super.dispatchGenericMotionEvent(event)
    }

    /** Pause menu > Quit game: a deliberate exit, so no crash report is offered afterwards. */
    private fun quitGame() {
        RunMarker(filesDir).markCleanExit()
        finish()
    }

    override fun onDestroy() {
        val leaving = isFinishing
        if (leaving) RunMarker(filesDir).markCleanExit()
        super.onDestroy()
        // The game lives in its own process: end it so the next game starts with fresh native state and
        // the launcher (another process) is shown again.
        if (leaving) Process.killProcess(Process.myPid())
    }

    override fun onResume() {
        super.onResume()
        overlays?.onResume()
    }

    override fun onPause() {
        overlays?.onPause()
        super.onPause()
    }

    /** SDL_SetWindowTitle lands here; the emulator puts its frame counter and FPS in the title. */
    override fun onTitleChanged(title: CharSequence?, color: Int) {
        super.onTitleChanged(title, color)
        GraphicsInitSignal.onFrameTitle(title)
        overlays?.onTitle(title)
    }

    override fun onWindowFocusChanged(hasFocus: Boolean) {
        super.onWindowFocusChanged(hasFocus)
        if (hasFocus) enterImmersiveMode()
    }

    private fun enterImmersiveMode() {
        window.addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON)
        window.attributes = window.attributes.apply {
            layoutInDisplayCutoutMode = WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_SHORT_EDGES
        }
        window.insetsController?.let { controller ->
            controller.systemBarsBehavior = WindowInsetsController.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE
            controller.hide(WindowInsets.Type.systemBars())
        }
    }
}
