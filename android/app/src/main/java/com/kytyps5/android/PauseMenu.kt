package com.kytyps5.android

import android.app.Activity
import android.view.Gravity
import android.view.View
import android.view.ViewGroup
import android.widget.FrameLayout
import android.widget.LinearLayout
import android.widget.ScrollView
import android.widget.TextView
import com.kytyps5.android.diagnostics.LiveKnobs
import com.kytyps5.android.ui.Shapes
import com.kytyps5.android.ui.Shapes.asTarget
import com.kytyps5.android.ui.OptionRow
import com.kytyps5.android.ui.Icons
import com.kytyps5.android.ui.Text
import com.kytyps5.android.ui.Theme
import com.kytyps5.android.ui.dp
import com.kytyps5.android.ui.nav.NavKey

/** What the in-game menu can change while the game runs. */
interface LiveSettings {
    var hudVisible: Boolean
    var controlsVisible: Boolean
    /** Master opacity of the on-screen controller in percent. */
    var controlsOpacity: Int
    fun knob(key: String): Int?
    fun setKnob(key: String, value: Int)
}

/** The pause menu's buttons that leave it. */
class PauseActions(
    val resume: () -> Unit,
    val editControls: () -> Unit,
    /** Saves the log bundle and returns a one-line result to show. */
    val saveLog: () -> String,
    val quit: () -> Unit,
)

/**
 * In-game pause menu, a bottom bar of tiles over a dimmed game: Resume, Settings (live options),
 * Edit controls, Save log, Quit game. Structure and keys follow CapyPS5's pause menu
 * (github.com/Ghael-V/CapyPS5, GPL-2.0): left/right choose, A accepts, B or Start returns to the game,
 * and inside Settings B goes back to the tiles. Opened by Back, a swipe from the left edge, the
 * controller Home button or Select + Start.
 */
class PauseMenu(
    private val activity: Activity,
    private val title: String,
    private val live: LiveSettings,
    private val actions: PauseActions,
) {
    private val status = Text.description(activity, "")
    private val tiles = LinearLayout(activity).apply { orientation = LinearLayout.HORIZONTAL }
    private val bar = buildBar()
    private val panel = buildPanel()

    val root: FrameLayout = FrameLayout(activity).apply {
        visibility = View.GONE
        setBackgroundColor(Theme.SCRIM)
        isClickable = true
        setOnClickListener { actions.resume() }
        addView(bar, FrameLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT, Gravity.BOTTOM))
        addView(panel, FrameLayout.LayoutParams(activity.dp(PANEL_WIDTH), ViewGroup.LayoutParams.MATCH_PARENT, Gravity.END))
    }

    val isOpen: Boolean get() = root.visibility == View.VISIBLE

    fun open() {
        status.text = ""
        root.visibility = View.VISIBLE
        showBar()
    }

    fun close() {
        root.visibility = View.GONE
    }

    /** Back and Start return to the game; Back inside Settings returns to the tiles first. */
    fun onNav(key: NavKey): Boolean = when (key) {
        NavKey.Back -> { if (panel.visibility == View.VISIBLE) showBar() else actions.resume(); true }
        NavKey.Menu -> { actions.resume(); true }
        else -> false
    }

    private fun showBar() {
        panel.visibility = View.GONE
        bar.visibility = View.VISIBLE
        tiles.getChildAt(0)?.requestFocus()
    }

    private fun showPanel() {
        bar.visibility = View.GONE
        panel.visibility = View.VISIBLE
        (panel.getChildAt(0) as? ViewGroup)?.let { column -> column.getChildAt(1)?.requestFocus() }
    }

    private fun buildBar(): View {
        val entries = listOf(
            Triple(R.drawable.ic_play, "Resume", actions.resume),
            Triple(R.drawable.ic_tune, "Settings", ::showPanel),
            Triple(R.drawable.ic_gamepad, "Edit controls", actions.editControls),
            Triple(R.drawable.ic_download, "Save log") { status.text = actions.saveLog() },
            Triple(R.drawable.ic_close, "Quit game", actions.quit),
        )
        entries.forEachIndexed { index, (icon, label, action) ->
            val danger = index == entries.lastIndex
            tiles.addView(tile(icon, label, danger, action), LinearLayout.LayoutParams(activity.dp(TILE_WIDTH), ViewGroup.LayoutParams.WRAP_CONTENT).apply {
                if (index > 0) marginStart = activity.dp(Theme.SPACE_S)
            })
        }
        return LinearLayout(activity).apply {
            orientation = LinearLayout.VERTICAL
            setBackgroundColor(Theme.PANEL)
            isClickable = true
            val pad = activity.dp(Theme.SPACE_L)
            setPadding(pad, activity.dp(Theme.SPACE_M), pad, activity.dp(Theme.SPACE_M))
            addView(Text.title(activity, title).apply { maxLines = 1 })
            addView(status)
            addView(tiles, LinearLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT).apply {
                topMargin = activity.dp(Theme.SPACE_S)
            })
            addView(
                Text.description(activity, "◀ ▶ Choose    Ⓐ Accept    Ⓑ Back to game    Start Resume"),
                LinearLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT).apply {
                    topMargin = activity.dp(Theme.SPACE_M)
                },
            )
        }
    }

    private fun tile(icon: Int, label: String, danger: Boolean, action: () -> Unit): View =
        LinearLayout(activity).apply {
            orientation = LinearLayout.VERTICAL
            gravity = Gravity.CENTER
            minimumHeight = activity.dp(TILE_HEIGHT)
            val color = if (danger) Theme.DANGER else Theme.TEXT
            addView(Icons.view(activity, icon, color, GLYPH_DP))
            addView(Text.body(activity, label, color).apply { gravity = Gravity.CENTER; typeface = Theme.SEMIBOLD }, LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT,
            ).apply { topMargin = activity.dp(Theme.SPACE_XS) })
            asTarget(Shapes.interactive(activity, Theme.RAISED, Theme.RAISED_PRESSED, Theme.RADIUS_M, Theme.LINE, Theme.BORDER))
            setOnClickListener { action() }
        }

    /** Live settings: only things that apply while the game runs. */
    private fun buildPanel(): ScrollView {
        val column = LinearLayout(activity).apply {
            orientation = LinearLayout.VERTICAL
            val pad = activity.dp(Theme.SPACE_L)
            setPadding(pad, pad, pad, pad)
            addView(Text.title(activity, "Settings"))
            addView(OptionRow.toggle(activity, "Performance HUD", "FPS, frame time, GPU load and temperatures.", live.hudVisible) { live.hudVisible = it })
            addView(OptionRow.toggle(activity, "Touch controls", "Shows the on-screen controller.", live.controlsVisible) { live.controlsVisible = it })
            addView(
                OptionRow.choice(
                    activity, "Touch controls opacity", "Applies at once and is remembered.",
                    OPACITIES.map { "$it%" to it }, nearest(live.controlsOpacity),
                ) { live.controlsOpacity = it },
            )
            addView(OptionRow.sectionHeader(activity, "Live knobs"))
            addView(knobToggle("Frame generation (experimental)", "CapyPS5 Framegen: shows generated frames in the ticks a slow game leaves empty (30 to 60). Adds about one frame of latency.", LiveKnobs.KEY_FRAMEGEN))
            addView(knobToggle("GPU submit pipeline", "Runs GPU submission in two stages. Diagnostic; changes apply within a second.", LiveKnobs.KEY_GPU_PIPE))
        }
        return ScrollView(activity).apply {
            visibility = View.GONE
            setBackgroundColor(Theme.PANEL)
            isClickable = true
            addView(column)
        }
    }

    private fun knobToggle(title: String, description: String, key: String): View =
        OptionRow.toggle(activity, title, description, live.knob(key) == 1) { live.setKnob(key, if (it) 1 else 0) }

    private fun nearest(value: Int): Int = OPACITIES.minByOrNull { kotlin.math.abs(it - value) } ?: OPACITIES.first()

    private companion object {
        const val PANEL_WIDTH = 380
        const val TILE_WIDTH = 124
        const val TILE_HEIGHT = 84
        const val GLYPH_DP = 24
        val OPACITIES = listOf(100, 75, 50, 25)
    }
}
