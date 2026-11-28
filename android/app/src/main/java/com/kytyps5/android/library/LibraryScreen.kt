package com.kytyps5.android.library

import android.content.Context
import android.view.Gravity
import android.view.View
import android.view.ViewGroup
import android.widget.FrameLayout
import android.widget.LinearLayout
import com.kytyps5.android.GameEntry
import com.kytyps5.android.ui.Buttons
import com.kytyps5.android.ui.Card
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
 * Library home in CapyPS5's layout (github.com/Ghael-V/CapyPS5, GPL-2.0): the selected game's key art
 * fills the screen under dark scrims, with the tab bar and icon buttons on top, a row of game tiles
 * below it, then the title, details, Play and ••• bottom-left and a row of gamepad hints. Tap or D-pad
 * onto a tile to select it, again to play. Gamepad map: A play, Y game options, Start settings, L1/R1
 * tabs, B back to the Games tab.
 */
class LibraryScreen(
    private val context: Context,
    covers: CoverLoader,
    heroArt: CoverLoader,
    private val actions: LibraryActions,
) {
    private val wide = context.isWide()
    private val keyArt = KeyArtBackground(context, heroArt)
    private val tileRow = GameTileRow(
        context, covers,
        onFocused = ::select,
        onActivated = actions::play,
        onLongPressed = actions::openGameOptions,
    )
    private val details = HeroPanel(
        context, compact = !wide,
        onPlay = { selected?.let(actions::play) },
        onOptions = { selected?.let(actions::openGameOptions) },
    )
    private val topBar = LibraryTopBar(
        context, wide, LibraryTab.entries.map { it.title }, onTab = ::switchTab,
        onAdd = actions::chooseFolder, onRescan = actions::rescan, onSettings = actions::openSettings,
    )
    private val status = Text.oneLine(Text.description(context, "")).apply { visibility = View.GONE }
    private val emptyMessage = Text.body(context, "", Theme.TEXT_DIM)
    private val content = FrameLayout(context)
    private var allGames: List<GameEntry> = emptyList()
    private var tab = LibraryTab.GAMES
    private var selected: GameEntry? = null
    private var accessGranted = true

    val root: View = FrameLayout(context).apply {
        addView(keyArt.root, ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT)
        val column = LinearLayout(context).apply {
            orientation = LinearLayout.VERTICAL
            val x = context.dp(if (wide) Theme.SCREEN_X else Theme.SPACE_M)
            setPadding(x, context.dp(Theme.SCREEN_Y), x, context.dp(Theme.SPACE_S + 4))
            addView(topBar.root, LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT))
            addView(content, LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, 0, 1f).apply {
                topMargin = context.dp(Theme.SCREEN_Y)
            })
            addView(status)
            if (context.resources.configuration.screenWidthDp >= HINTS_MIN_DP) addView(hintBar(), LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT,
            ).apply { topMargin = context.dp(Theme.SPACE_S + 4) })
        }
        addView(column, ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT)
    }

    init {
        topBar.setActive(tab.ordinal)
        topBar.refreshGamepad()
    }

    fun setStatus(text: String) {
        status.text = text
        status.visibility = if (text.isEmpty()) View.GONE else View.VISIBLE
        emptyMessage.text = text
    }

    fun setAccessGranted(granted: Boolean) {
        accessGranted = granted
        if (allGames.isEmpty()) showEmpty()
    }

    /** Shows [games]; [preferredPath] (the last played game) is selected if present. */
    fun setGames(games: List<GameEntry>, preferredPath: String?) {
        allGames = games
        topBar.refreshGamepad()
        refreshList(preferredPath)
    }

    /** Re-reads the details line, e.g. after settings were applied. */
    fun refreshSummary() {
        selected?.let { details.bind(it, actions.summaryFor(it)) }
    }

    /**
     * Controller keys the library handles itself; D-pad moves and A clicks are left to the focus system
     * (selection follows focus, so A on a tile plays it). Back returns to the Games tab and is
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
            topBar.setActive(index)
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
        val pick = games.firstOrNull { it.path == preferredPath } ?: games.firstOrNull { it.path == selected?.path } ?: games.firstOrNull()
        if (pick == null) {
            selected = null
            keyArt.show(null)
            showEmpty()
            return
        }
        showLibrary()
        tileRow.setGames(games)
        select(pick)
        tileRow.root.post { tileRow.focusSelected() }
    }

    private fun select(game: GameEntry) {
        if (game.path == selected?.path && details.root.parent != null) {
            tileRow.select(game.path)
            return
        }
        selected = game
        tileRow.select(game.path)
        details.bind(game, actions.summaryFor(game))
        keyArt.show(game)
        actions.selectionChanged(game)
    }

    /** Gamepad legend, as CapyPS5 shows it under the library: button in white, action in grey. */
    private fun hintBar(): View = LinearLayout(context).apply {
        HINTS.forEach { (button, label) ->
            addView(Text.body(context, button).apply { typeface = Theme.SEMIBOLD; textSize = Theme.TEXT_CAPTION })
            addView(Text.description(context, label), LinearLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT).apply {
                marginStart = context.dp(Theme.SPACE_XS + 2)
                marginEnd = context.dp(Theme.SPACE_M)
            })
        }
    }

    private fun showLibrary() {
        content.removeAllViews()
        detach(tileRow.root)
        detach(details.root)
        val body = LinearLayout(context).apply { orientation = LinearLayout.VERTICAL }
        body.addView(tileRow.root, LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT))
        body.addView(View(context), LinearLayout.LayoutParams(1, 0, 1f))
        body.addView(details.root, LinearLayout.LayoutParams(
            if (wide) minOf(context.resources.displayMetrics.widthPixels, context.dp(DETAILS_MAX_DP)) else ViewGroup.LayoutParams.MATCH_PARENT,
            ViewGroup.LayoutParams.WRAP_CONTENT,
        ))
        content.addView(body, ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT)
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
            minOf(context.resources.displayMetrics.widthPixels - context.dp(Theme.SPACE_XL), context.dp(Theme.DIALOG_MAX_WIDTH)),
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
        const val DETAILS_MAX_DP = 560
        /** Below this width (phones) the gamepad hints are left out. */
        const val HINTS_MIN_DP = 480
        val HINTS = listOf("Ⓐ" to "Play", "Ⓨ" to "Game options", "Start" to "Settings", "L1 / R1" to "Tabs")
    }
}
