package com.kytyps5.android

import android.annotation.SuppressLint
import android.app.Activity
import android.graphics.Color
import android.graphics.Rect
import android.graphics.drawable.GradientDrawable
import android.view.Gravity
import android.view.InputDevice
import android.view.MotionEvent
import android.view.View
import android.view.ViewGroup
import android.widget.FrameLayout
import android.widget.TextView
import com.kytyps5.android.diagnostics.CrashReports
import com.kytyps5.android.diagnostics.LiveKnobsFile
import com.kytyps5.android.hud.PerformanceHud
import com.kytyps5.android.input.ControllerEditor
import com.kytyps5.android.input.GamepadBridge
import com.kytyps5.android.input.OverlayProfileStore
import com.kytyps5.android.input.SdlPadSink
import com.kytyps5.android.input.TouchControllerView
import com.kytyps5.android.ui.nav.NavKey
import java.io.File
import org.libsdl.app.KytyVirtualPad

/** What GameOverlays needs from the game screen. */
class GameOverlayConfig(
    val gamePath: String?,
    val title: String,
    val touchControls: Boolean,
    val hud: Boolean,
    val controlsOpacity: Int,
    /** Leaves the game; the pause menu's Quit game. */
    val quit: () -> Unit,
    /** Called when the menu opens or closes so the activity can move focus and release held keys. */
    val onMenuChanged: (open: Boolean) -> Unit,
)

/**
 * Everything GameActivity draws over the SDL surface: the touch controller, its layout editor, the
 * performance HUD, the pause menu and the left-edge swipe strip that opens it. The container never
 * consumes touches outside the controller and the strip, so with the controller hidden SDL receives
 * them as before (tap = Cross). The edge swipe and menu behaviour follow CapyPS5
 * (github.com/Ghael-V/CapyPS5, GPL-2.0).
 */
class GameOverlays(
    private val activity: Activity,
    private val config: GameOverlayConfig,
    private val launcherSettings: LauncherSettings,
) {
    private val density = activity.resources.displayMetrics.density
    private val Int.dp: Int get() = (this * density).toInt()
    private val bridge = GamepadBridge(SdlPadSink)
    private val store = OverlayProfileStore(File(activity.filesDir, OverlayProfileStore.DIRECTORY_NAME))
    private val controller = TouchControllerView(activity) { bridge.update(it) }
    private val editor = ControllerEditor(activity, controller, store, config.gamePath) { menuButton.visibility = View.VISIBLE }
    private val performanceHud = PerformanceHud(activity)
    private val knobs = LiveKnobsFile(activity.filesDir)
    private var hudWanted = config.hud
    private var opacityPercent = config.controlsOpacity
    private val menuButton = TextView(activity).apply {
        text = "⋯"
        textSize = 22f
        gravity = Gravity.CENTER
        setTextColor(Color.WHITE)
        alpha = 0.7f
        background = GradientDrawable().apply {
            shape = GradientDrawable.OVAL
            setColor(Color.argb(120, 0, 0, 0))
        }
        setOnClickListener { openMenu() }
    }
    private val pauseMenu = PauseMenu(activity, config.title, LiveState(), PauseActions(
        resume = { closeMenu() },
        editControls = {
            closeMenu()
            setControllerVisible(true)
            menuButton.visibility = View.GONE
            editor.open()
        },
        saveLog = ::saveLog,
        quit = config.quit,
    ))

    val root: View = FrameLayout(activity).apply {
        addView(controller, FrameLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT))
        // Top-left corner just below L2/L1: game titles and HUDs are usually centred at the top.
        addView(performanceHud.view, FrameLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT, Gravity.TOP or Gravity.START).apply {
            val metrics = activity.resources.displayMetrics
            topMargin = (minOf(metrics.widthPixels, metrics.heightPixels) * HUD_TOP_FRACTION).toInt()
            leftMargin = 12.dp
        })
        addView(editor.view, FrameLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT, Gravity.TOP or Gravity.CENTER_HORIZONTAL).apply {
            topMargin = 8.dp
        })
        addView(menuButton, FrameLayout.LayoutParams(40.dp, 40.dp, Gravity.BOTTOM or Gravity.CENTER_HORIZONTAL).apply {
            bottomMargin = 6.dp
        })
        addView(edgeStrip(), FrameLayout.LayoutParams(EDGE_WIDTH.dp, ViewGroup.LayoutParams.MATCH_PARENT, Gravity.START))
        addView(pauseMenu.root, FrameLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT))
    }

    val isMenuOpen: Boolean get() = pauseMenu.isOpen

    init {
        KytyVirtualPad.install()
        controller.layout = store.load(config.gamePath).layout
        controller.alpha = opacityPercent / PERCENT
        setControllerVisible(config.touchControls && !hasPhysicalGamepad())
        performanceHud.view.visibility = if (hudWanted) View.VISIBLE else View.GONE
    }

    fun onResume() {
        if (hudWanted) performanceHud.start()
    }

    fun onPause() {
        controller.releaseAll()
        performanceHud.stop()
    }

    fun onTitle(title: CharSequence?) = performanceHud.onTitle(title)

    fun openMenu() {
        if (pauseMenu.isOpen || editor.isOpen) return
        controller.releaseAll()
        config.onMenuChanged(true)
        pauseMenu.open()
    }

    fun closeMenu() {
        if (!pauseMenu.isOpen) return
        pauseMenu.close()
        config.onMenuChanged(false)
    }

    /** Back toggles the menu: opens it in game, closes it (or leaves a sub-panel) when open. */
    fun onBack() {
        if (editor.isOpen) return
        if (pauseMenu.isOpen) pauseMenu.onNav(NavKey.Back) else openMenu()
    }

    /** Controller keys while the menu is open; true when used. */
    fun onNav(key: NavKey): Boolean = pauseMenu.isOpen && pauseMenu.onNav(key)

    private fun saveLog(): String {
        val finding = CrashReports(activity).currentRun() ?: return "No run information to save."
        return CrashReports(activity).saveToDownloads(finding).fold(
            onSuccess = { "Saved to $it" },
            onFailure = { "Could not save the log: ${it.message}" },
        )
    }

    /** A strip along the left edge: a rightward drag of a few finger widths opens the menu. */
    @SuppressLint("ClickableViewAccessibility")
    private fun edgeStrip(): View = View(activity).apply {
        var startX = 0f
        var fired = false
        setOnTouchListener { _, event ->
            when (event.actionMasked) {
                MotionEvent.ACTION_DOWN -> { startX = event.x; fired = false }
                MotionEvent.ACTION_MOVE -> if (!fired && event.rawX - startX > SWIPE_OPEN.dp) { fired = true; openMenu() }
            }
            true
        }
        // The system back gesture would take a swipe from the very edge: exclude the strip from it.
        addOnLayoutChangeListener { v, l, t, r, b, _, _, _, _ -> v.systemGestureExclusionRects = listOf(Rect(0, 0, r - l, b - t)) }
    }

    private fun setControllerVisible(visible: Boolean) {
        controller.releaseAll()
        controller.visibility = if (visible) View.VISIBLE else View.GONE
        // Once SDL knows the virtual pad it stays connected; hiding only stops input.
        if (visible) KytyVirtualPad.setWanted(true)
    }

    private fun setHudVisible(visible: Boolean) {
        hudWanted = visible
        performanceHud.view.visibility = if (visible) View.VISIBLE else View.GONE
        if (visible) performanceHud.start() else performanceHud.stop()
    }

    /** A real controller makes the touch overlay redundant; it can still be shown from the menu. */
    private fun hasPhysicalGamepad(): Boolean = InputDevice.getDeviceIds().any { id ->
        val device = InputDevice.getDevice(id) ?: return@any false
        !device.isVirtual && device.supportsSource(InputDevice.SOURCE_GAMEPAD)
    }

    /** The pause menu's view of the running game. */
    private inner class LiveState : LiveSettings {
        override var hudVisible: Boolean
            get() = hudWanted
            set(value) = setHudVisible(value)
        override var controlsVisible: Boolean
            get() = controller.visibility == View.VISIBLE
            set(value) = setControllerVisible(value)
        override var controlsOpacity: Int
            get() = opacityPercent
            set(value) {
                opacityPercent = value
                controller.alpha = value / PERCENT
                launcherSettings.controlsOpacity = value
            }

        override fun knob(key: String): Int? = knobs.read(key)
        override fun setKnob(key: String, value: Int) {
            knobs.write(key, value)
        }
    }

    private companion object {
        const val HUD_TOP_FRACTION = 0.13f
        const val EDGE_WIDTH = 28
        const val SWIPE_OPEN = 72
        const val PERCENT = 100f
    }
}
