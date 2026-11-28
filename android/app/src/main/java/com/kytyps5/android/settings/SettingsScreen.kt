package com.kytyps5.android.settings

import android.view.Gravity
import android.view.View
import android.view.ViewGroup
import android.widget.HorizontalScrollView
import android.widget.LinearLayout
import android.widget.ScrollView
import android.widget.TextView
import com.kytyps5.android.LauncherSettings
import com.kytyps5.android.ui.Buttons
import com.kytyps5.android.ui.ModalDialog
import com.kytyps5.android.ui.Shapes
import com.kytyps5.android.ui.Shapes.asTarget
import com.kytyps5.android.ui.Text
import com.kytyps5.android.ui.Theme
import com.kytyps5.android.ui.dp
import com.kytyps5.android.ui.isWide
import com.kytyps5.android.ui.nav.NavKey

/**
 * Full-screen settings: a tab rail on the left (a strip on phones), a scrolling option panel on
 * the right and a sticky bar with Restore defaults, Cancel and Apply. Edits are staged in an
 * immutable [SettingsDraft] and only written on Apply. [onClose] receives whether anything was applied.
 */
class SettingsScreen(
    private val host: SettingsHost,
    private val settings: LauncherSettings,
    private val scope: SettingsScope,
    private val onClose: (applied: Boolean) -> Unit,
) {
    private val activity = host.activity
    private val tabs = SettingsTab.forScope(scope)
    private val initial = SettingsDraft.load(scope, settings, host.presets)
    private var draft = initial
    private var current = tabs.first()
    private val railItems = LinkedHashMap<SettingsTab, TextView>()
    private val panel = LinearLayout(activity).apply { orientation = LinearLayout.VERTICAL }
    private val scroller = ScrollView(activity).apply { isFillViewport = false; addView(panel) }

    val root: View = build()

    /** Redraws the open tab, e.g. after the host changed something the tab displays. */
    fun rebuildPanel(keepScroll: Boolean = true) {
        val scrollY = if (keepScroll) scroller.scrollY else 0
        panel.removeAllViews()
        panel.addView(Text.display(activity, current.title), gap(Theme.SPACE_S))
        panel.addView(current.build(tabEnv()))
        scroller.post { scroller.scrollTo(0, scrollY) }
    }

    /**
     * Controller keys, after CapyPS5's settings (github.com/Ghael-V/CapyPS5, GPL-2.0): the tab list and the
     * option panel are two levels. Right/A on a tab enters the panel; Left (past the first control) or
     * B returns to the tab list; B on the tab list and Start close the screen. L1/R1 switch tabs.
     */
    fun onNav(key: NavKey): Boolean {
        val focus = activity.currentFocus
        val inPanel = focus != null && isInPanel(focus)
        return when (key) {
            NavKey.Back -> { if (inPanel) focusRail() else requestClose(); true }
            NavKey.Menu -> { requestClose(); true }
            NavKey.TabLeft -> stepTab(-1)
            NavKey.TabRight -> stepTab(1)
            NavKey.Right, NavKey.Confirm -> if (!inPanel && focus != null && railItems.containsValue(focus)) { enterPanel(); true } else false
            NavKey.Left -> if (inPanel && focus?.focusSearch(View.FOCUS_LEFT)?.let { isInPanel(it) } != true) { focusRail(); true } else false
            else -> false
        }
    }

    private fun stepTab(delta: Int): Boolean {
        val next = tabs.getOrNull(tabs.indexOf(current) + delta) ?: return true
        selectTab(next)
        return true
    }

    private fun isInPanel(view: View): Boolean {
        var node: View? = view
        while (node != null) {
            if (node === panel) return true
            node = node.parent as? View
        }
        return false
    }

    private fun focusRail() {
        railItems[current]?.requestFocus()
    }

    private fun enterPanel() {
        val focusables = ArrayList<View>()
        panel.addFocusables(focusables, View.FOCUS_DOWN)
        focusables.firstOrNull()?.requestFocus()
    }

    fun requestClose() {
        if (draft == initial) onClose(false) else confirmDiscard()
    }

    private fun tabEnv() = TabEnv(
        host = host,
        scope = scope,
        settings = settings,
        draft = draft,
        edit = { change -> draft = change(draft) },
        rebuild = ::rebuildPanel,
    )

    private fun build(): View {
        val body = LinearLayout(activity).apply {
            orientation = if (activity.isWide()) LinearLayout.HORIZONTAL else LinearLayout.VERTICAL
            addView(rail(), if (activity.isWide()) {
                LinearLayout.LayoutParams(activity.dp(Theme.RAIL_WIDTH), ViewGroup.LayoutParams.MATCH_PARENT)
            } else {
                LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT)
            })
            addView(scroller, LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.MATCH_PARENT, 1f).also {
                if (!activity.isWide()) { it.width = ViewGroup.LayoutParams.MATCH_PARENT; it.height = 0; it.weight = 1f }
            })
        }
        val side = panelSidePadding()
        panel.setPadding(side, activity.dp(Theme.SPACE_L), side, activity.dp(Theme.SPACE_L))
        selectTab(current)
        railItems[current]?.post { focusRail() }
        return LinearLayout(activity).apply {
            orientation = LinearLayout.VERTICAL
            setBackgroundColor(Theme.INK)
            addView(header())
            addView(body, LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, 0, 1f))
            addView(bottomBar())
        }
    }

    private fun header(): View {
        val title = (scope as? SettingsScope.Game)?.game?.title ?: "Settings"
        val subtitle = if (scope is SettingsScope.Game) "Changes here apply to this game only." else "Defaults for every game."
        val texts = LinearLayout(activity).apply {
            orientation = LinearLayout.VERTICAL
            addView(Text.oneLine(Text.title(activity, title)))
            addView(Text.description(activity, subtitle))
        }
        return LinearLayout(activity).apply {
            gravity = Gravity.CENTER_VERTICAL
            setBackgroundColor(Theme.PANEL)
            val pad = activity.dp(Theme.SPACE_L)
            setPadding(pad, activity.dp(Theme.SPACE_M), pad, activity.dp(Theme.SPACE_M))
            addView(texts, LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f))
        }
    }

    private fun rail(): View {
        val items = LinearLayout(activity).apply {
            orientation = if (activity.isWide()) LinearLayout.VERTICAL else LinearLayout.HORIZONTAL
            val pad = activity.dp(Theme.SPACE_M)
            setPadding(pad, pad, pad, pad)
        }
        tabs.forEach { tab ->
            val item = railItem(tab)
            railItems[tab] = item
            items.addView(item, LinearLayout.LayoutParams(
                if (activity.isWide()) ViewGroup.LayoutParams.MATCH_PARENT else ViewGroup.LayoutParams.WRAP_CONTENT,
                ViewGroup.LayoutParams.WRAP_CONTENT,
            ).apply {
                if (activity.isWide()) bottomMargin = activity.dp(Theme.SPACE_S) else marginEnd = activity.dp(Theme.SPACE_S)
            })
        }
        val container: View = if (activity.isWide()) ScrollView(activity).apply { addView(items) }
        else HorizontalScrollView(activity).apply { isHorizontalScrollBarEnabled = false; addView(items) }
        container.setBackgroundColor(Theme.PANEL)
        return container
    }

    private fun railItem(tab: SettingsTab) = TextView(activity).apply {
        text = tab.title
        textSize = Theme.TEXT_BODY
        typeface = Theme.BODY_MEDIUM
        gravity = Gravity.CENTER_VERTICAL
        minHeight = activity.dp(Theme.TARGET_MIN)
        val pad = activity.dp(Theme.SPACE_M)
        setPadding(pad, 0, pad, 0)
        setOnClickListener { selectTab(tab) }
        // D-pad and stick moves over the tab list show that tab straight away.
        setOnFocusChangeListener { _, hasFocus -> if (hasFocus && current != tab) selectTab(tab) }
    }

    private fun selectTab(tab: SettingsTab) {
        current = tab
        railItems.forEach { (item, view) ->
            val selected = item == tab
            view.setTextColor(if (selected) Theme.ACCENT else Theme.TEXT_DIM)
            view.asTarget(Shapes.interactive(activity, if (selected) Theme.RAISED else Theme.PANEL, Theme.RAISED_PRESSED, Theme.RADIUS_M, selected = selected))
        }
        rebuildPanel(keepScroll = false)
    }

    private fun bottomBar(): View {
        val restore = Buttons.secondary(activity, "Restore defaults") { confirmRestore() }
        val cancel = Buttons.secondary(activity, "Cancel") { requestClose() }
        val apply = Buttons.primary(activity, "Apply") { apply() }
        return LinearLayout(activity).apply {
            gravity = Gravity.CENTER_VERTICAL
            setBackgroundColor(Theme.PANEL)
            val pad = activity.dp(Theme.SPACE_M)
            setPadding(pad, pad, pad, pad)
            addView(restore)
            addView(View(activity), LinearLayout.LayoutParams(0, 1, 1f))
            addView(cancel, gap(0, end = Theme.SPACE_S))
            addView(apply)
        }
    }

    private fun apply() {
        val errors = draft.errors()
        if (errors.isNotEmpty()) {
            if (SettingsTab.GAME in tabs) selectTab(SettingsTab.GAME)
            ModalDialog.message(activity, "Fix these first", errors.joinToString("\n"))
            return
        }
        draft.save(scope, settings, host.presets)
        onClose(true)
    }

    private fun confirmRestore() {
        ModalDialog(activity, "Restore defaults?")
            .content(Text.body(activity, "Every option on every tab goes back to its default. Nothing is saved until you press Apply.", Theme.TEXT_DIM))
            .secondary("Keep my settings")
            .primary("Restore defaults") {
                draft = SettingsDraft.defaults(scope)
                rebuildPanel()
                true
            }
            .show()
    }

    private fun confirmDiscard() {
        ModalDialog(activity, "Discard changes?")
            .content(Text.body(activity, "You changed settings that have not been applied.", Theme.TEXT_DIM))
            .secondary("Keep editing")
            .primary("Discard") { onClose(false); true }
            .show()
    }

    private fun panelSidePadding(): Int {
        val metrics = activity.resources.displayMetrics
        val railPx = if (activity.isWide()) activity.dp(Theme.RAIL_WIDTH) else 0
        val free = metrics.widthPixels - railPx - activity.dp(Theme.PANEL_MAX_WIDTH)
        return maxOf(activity.dp(Theme.SPACE_L), free / 2)
    }

    private fun gap(topDp: Int, end: Int = 0) = LinearLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT).apply {
        topMargin = activity.dp(topDp)
        marginEnd = activity.dp(end)
    }
}
