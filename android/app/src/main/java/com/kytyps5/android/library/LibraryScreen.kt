package com.kytyps5.android.library

import android.content.Context
import android.graphics.drawable.ColorDrawable
import android.graphics.drawable.StateListDrawable
import android.view.Gravity
import android.view.View
import android.view.ViewGroup
import android.widget.AdapterView
import android.widget.FrameLayout
import android.widget.GridView
import android.widget.LinearLayout
import android.widget.TextView
import com.kytyps5.android.GameEntry
import com.kytyps5.android.ui.Buttons
import com.kytyps5.android.ui.Card
import com.kytyps5.android.ui.Shapes
import com.kytyps5.android.ui.Shapes.asTarget
import com.kytyps5.android.ui.Text
import com.kytyps5.android.ui.Theme
import com.kytyps5.android.ui.dp
import com.kytyps5.android.ui.isWide
import com.kytyps5.android.ui.nav.NavKey

/** Actions the library home asks the host to perform. */
interface LibraryActions {
    fun play(game: GameEntry)
    fun openGameSettings(game: GameEntry)
    fun openGameOptions(game: GameEntry)
    fun openSettings()
    fun chooseFolder()
    fun rescan()
    fun grantAccess()
    fun summaryFor(game: GameEntry): String
    fun selectionChanged(game: GameEntry)
    /** Paths of recently played games, newest first. */
    fun recentPaths(): List<String>
}

/** Tabs of the library; L1/R1 move between them. Trophies are not offered: the emulator has no trophy data to show. */
enum class LibraryTab(val title: String) { GAMES("Games"), RECENT("Recently played") }

/**
 * Library home: a bar with the tabs, the selected game as a key-art banner with PLAY and •••, the
 * game grid and a row of gamepad hints. Tap or D-pad onto a card to select it, again to play. Gamepad
 * map after CapyPS5 (github.com/Ghael-V/CapyPS5, GPL-2.0): A play, Y game options, Start settings,
 * L1/R1 tabs, B back to the Games tab.
 */
class LibraryScreen(
    private val context: Context,
    private val covers: CoverLoader,
    heroArt: CoverLoader,
    private val actions: LibraryActions,
) {
    private val wide = context.isWide()
    private val adapter = GameCardAdapter(context, covers, context.dp(Theme.CARD_COVER))
    private val hero = HeroPanel(
        context, heroArt, compact = !wide,
        onPlay = { selected?.let(actions::play) },
        onOptions = { selected?.let(actions::openGameOptions) },
    )
    private val status = Text.oneLine(Text.description(context, ""))
    private val emptyMessage = Text.body(context, "", Theme.TEXT_DIM)
    private val content = FrameLayout(context)
    private val grid = buildGrid()
    private val tabViews = LibraryTab.entries.associateWith { tabView(it) }
    private var allGames: List<GameEntry> = emptyList()
    private var tab = LibraryTab.GAMES
    private var selected: GameEntry? = null
    private var accessGranted = true

    val root: View = LinearLayout(context).apply {
        orientation = LinearLayout.VERTICAL
        setBackgroundColor(Theme.INK)
        addView(topBar())
        addView(content, LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, 0, 1f))
        addView(hintBar())
    }

    init {
        renderTabs()
    }

    fun setStatus(text: String) {
        status.text = text
        emptyMessage.text = text
    }

    fun setAccessGranted(granted: Boolean) {
        accessGranted = granted
        if (allGames.isEmpty()) showEmpty()
    }

    /** Shows [games]; [preferredPath] (the last played game) is selected if present. */
    fun setGames(games: List<GameEntry>, preferredPath: String?) {
        allGames = games
        refreshList(preferredPath)
    }

    /** Re-reads the hero summary, e.g. after settings were applied. */
    fun refreshSummary() {
        selected?.let { hero.bind(it, actions.summaryFor(it)) }
    }

    /**
     * Controller keys the library handles itself; D-pad moves and A clicks are left to the focus system
     * (selection follows focus, so A on a card plays it). Back returns to the Games tab and is
     * otherwise left alone, so the system Back key still leaves the launcher.
     */
    fun onNav(key: NavKey): Boolean = when (key) {
        NavKey.TabLeft -> switchTab(tab.ordinal - 1)
        NavKey.TabRight -> switchTab(tab.ordinal + 1)
        NavKey.Menu -> { actions.openSettings(); true }
        NavKey.Secondary -> selected?.let { actions.openGameOptions(it); true } ?: false
        NavKey.Back -> if (tab != LibraryTab.GAMES) switchTab(LibraryTab.GAMES.ordinal) else false
        else -> false
    }

    private fun switchTab(index: Int): Boolean {
        val target = LibraryTab.entries.getOrNull(index) ?: return true
        if (target != tab) {
            tab = target
            renderTabs()
            refreshList(null)
        }
        return true
    }

    private fun visibleGames(): List<GameEntry> = when (tab) {
        LibraryTab.GAMES -> allGames
        LibraryTab.RECENT -> actions.recentPaths().mapNotNull { path -> allGames.firstOrNull { it.path == path } }
    }

    private fun refreshList(preferredPath: String?) {
        val games = visibleGames()
        adapter.games = games
        val pick = games.firstOrNull { it.path == preferredPath } ?: games.firstOrNull { it.path == selected?.path } ?: games.firstOrNull()
        if (pick == null) {
            selected = null
            showEmpty()
            return
        }
        showLibrary()
        select(pick)
        grid.post { grid.setSelection(games.indexOf(pick)); grid.requestFocus() }
    }

    private fun select(game: GameEntry) {
        selected = game
        adapter.selectedPath = game.path
        hero.bind(game, actions.summaryFor(game))
        actions.selectionChanged(game)
    }

    private fun topBar(): View {
        val pad = context.dp(Theme.SPACE_L)
        return LinearLayout(context).apply {
            gravity = Gravity.CENTER_VERTICAL
            setBackgroundColor(Theme.PANEL)
            setPadding(pad, context.dp(Theme.SPACE_S), pad, context.dp(Theme.SPACE_S))
            if (wide) addView(Text.display(context, context.getString(com.kytyps5.android.R.string.app_name)).apply { setPadding(0, 0, context.dp(Theme.SPACE_L), 0) })
            tabViews.values.forEach { addView(it, LinearLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT).apply {
                marginEnd = context.dp(Theme.SPACE_S)
            }) }
            addView(status, LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f).apply {
                marginStart = context.dp(Theme.SPACE_M)
                marginEnd = context.dp(Theme.SPACE_M)
            })
            addView(Buttons.icon(context, "↻", "Rescan games") { actions.rescan() })
            addView(Buttons.secondary(context, "Settings") { actions.openSettings() }, LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT,
            ).apply { marginStart = context.dp(Theme.SPACE_S) })
        }
    }

    private fun tabView(target: LibraryTab): TextView = TextView(context).apply {
        text = target.title
        textSize = Theme.TEXT_BODY
        typeface = Theme.BODY_MEDIUM
        gravity = Gravity.CENTER
        minHeight = context.dp(Theme.TARGET_MIN)
        setPadding(context.dp(Theme.SPACE_M), 0, context.dp(Theme.SPACE_M), 0)
        setOnClickListener { switchTab(target.ordinal) }
    }

    private fun renderTabs() {
        tabViews.forEach { (item, view) ->
            val on = item == tab
            view.setTextColor(if (on) Theme.ACCENT else Theme.TEXT_DIM)
            view.asTarget(Shapes.interactive(context, if (on) Theme.RAISED else Theme.PANEL, Theme.RAISED_PRESSED, Theme.RADIUS_M, selected = on))
        }
    }

    /** Gamepad legend, as CapyPS5 shows it under the library. */
    private fun hintBar(): View = LinearLayout(context).apply {
        gravity = Gravity.CENTER
        setBackgroundColor(Theme.PANEL)
        setPadding(context.dp(Theme.SPACE_M), context.dp(Theme.SPACE_S), context.dp(Theme.SPACE_M), context.dp(Theme.SPACE_S))
        HINTS.forEach { (button, label) ->
            addView(Text.mono(context, button, Theme.ACCENT))
            addView(Text.description(context, label), LinearLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT).apply {
                marginStart = context.dp(Theme.SPACE_XS)
                marginEnd = context.dp(Theme.SPACE_L)
            })
        }
    }

    private fun buildGrid() = GridView(context).apply {
        adapter = this@LibraryScreen.adapter
        numColumns = GridView.AUTO_FIT
        columnWidth = context.dp(Theme.CARD_COVER + Theme.SPACE_L)
        stretchMode = GridView.STRETCH_SPACING_UNIFORM
        verticalSpacing = context.dp(Theme.SPACE_S)
        clipToPadding = false
        selector = focusSelector()
        setDrawSelectorOnTop(true)
        val pad = context.dp(Theme.SPACE_M)
        setPadding(pad, pad, pad, pad)
        onItemClickListener = AdapterView.OnItemClickListener { _, _, position, _ -> onCardClicked(adapter.getItem(position) as GameEntry) }
        onItemLongClickListener = AdapterView.OnItemLongClickListener { _, _, position, _ ->
            actions.openGameOptions(adapter.getItem(position) as GameEntry)
            true
        }
        onItemSelectedListener = object : AdapterView.OnItemSelectedListener {
            override fun onItemSelected(parent: AdapterView<*>?, view: View?, position: Int, id: Long) {
                val game = adapter.getItem(position) as GameEntry
                if (game.path != selected?.path) select(game)
            }

            override fun onNothingSelected(parent: AdapterView<*>?) = Unit
        }
    }

    private fun focusSelector() = StateListDrawable().apply {
        val ring = Shapes.rounded(context, 0, Theme.RADIUS_M, Theme.FOCUS_RING, Theme.FOCUS_BORDER)
        addState(intArrayOf(android.R.attr.state_selected), ring)
        addState(intArrayOf(android.R.attr.state_pressed), Shapes.rounded(context, Theme.RAISED_PRESSED and PRESS_ALPHA, Theme.RADIUS_M))
        addState(intArrayOf(), ColorDrawable(0))
    }

    private fun onCardClicked(game: GameEntry) {
        if (game.path == selected?.path) actions.play(game) else select(game)
    }

    private fun showLibrary() {
        content.removeAllViews()
        detach(hero.root)
        detach(grid)
        val body = LinearLayout(context).apply {
            orientation = LinearLayout.VERTICAL
            val pad = context.dp(Theme.SPACE_L)
            setPadding(pad, pad, pad, 0)
        }
        // The hero's key art stretches to whatever height it gets; cap it so the game grid always shows.
        val heroShare = if (wide) HERO_SHARE_WIDE else HERO_SHARE_TALL
        val heroHeight = (context.resources.displayMetrics.heightPixels * heroShare).toInt()
        body.addView(hero.root, LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, heroHeight))
        body.addView(grid, LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, 0, 1f).apply {
            topMargin = context.dp(Theme.SPACE_S)
        })
        content.addView(body)
    }

    private fun showEmpty() {
        content.removeAllViews()
        detach(emptyMessage)
        val recentEmpty = tab == LibraryTab.RECENT && allGames.isNotEmpty()
        val buttons = LinearLayout(context).apply {
            orientation = LinearLayout.VERTICAL
            if (!recentEmpty) {
                if (!accessGranted) addView(Buttons.primary(context, "Grant all-files access") { actions.grantAccess() }, buttonParams())
                addView(Buttons.secondary(context, "Choose games folder") { actions.chooseFolder() }, buttonParams())
                addView(Buttons.secondary(context, "Rescan") { actions.rescan() }, buttonParams())
            }
        }
        val card = Card.surface(
            context,
            Text.title(context, if (recentEmpty) "Nothing played yet" else if (accessGranted) "No games found" else "Allow access to your games"),
            (if (recentEmpty) Text.body(context, "Games you start show up here.", Theme.TEXT_DIM) else emptyMessage)
                .apply { setPadding(0, context.dp(Theme.SPACE_S), 0, context.dp(Theme.SPACE_M)) },
            buttons,
        )
        content.addView(card, FrameLayout.LayoutParams(
            minOf(context.resources.displayMetrics.widthPixels - context.dp(Theme.SPACE_XL), context.dp(Theme.PANEL_MAX_WIDTH)),
            ViewGroup.LayoutParams.WRAP_CONTENT,
            Gravity.CENTER,
        ))
    }

    private fun detach(view: View) {
        (view.parent as? ViewGroup)?.removeView(view)
    }

    private fun buttonParams() = LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT).apply {
        topMargin = context.dp(Theme.SPACE_S)
    }

    private companion object {
        /** Share of the screen height the hero may take: landscape, then portrait. */
        const val HERO_SHARE_WIDE = 0.52f
        const val HERO_SHARE_TALL = 0.42f

        const val PRESS_ALPHA = 0x66FFFFFF
        val HINTS = listOf("Ⓐ" to "Play", "Ⓨ" to "Game options", "Start" to "Settings", "L1 / R1" to "Tabs")
    }

}
