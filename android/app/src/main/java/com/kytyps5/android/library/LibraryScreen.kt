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
import com.kytyps5.android.GameEntry
import com.kytyps5.android.ui.Buttons
import com.kytyps5.android.ui.Card
import com.kytyps5.android.ui.Shapes
import com.kytyps5.android.ui.Text
import com.kytyps5.android.ui.Theme
import com.kytyps5.android.ui.dp
import com.kytyps5.android.ui.isWide

/** Actions the library home asks the host to perform. */
interface LibraryActions {
    fun play(game: GameEntry)
    fun openGameSettings(game: GameEntry)
    fun openSettings()
    fun chooseFolder()
    fun rescan()
    fun grantAccess()
    fun summaryFor(game: GameEntry): String
    fun selectionChanged(game: GameEntry)
}

/**
 * Library home: a wordmark bar, the selected game as a hero with a PLAY button, and a grid of
 * game cards. Tap or D-pad onto a card to select it, tap it again (or press PLAY) to start.
 */
class LibraryScreen(
    private val context: Context,
    private val covers: CoverLoader,
    private val actions: LibraryActions,
) {
    private val wide = context.isWide()
    private val adapter = GameCardAdapter(context, covers, context.dp(Theme.CARD_COVER))
    private val hero = HeroPanel(
        context, covers, compact = !wide,
        onPlay = { selected?.let(actions::play) },
        onSettings = { selected?.let(actions::openGameSettings) },
    )
    private val status = Text.oneLine(Text.description(context, ""))
    private val emptyMessage = Text.body(context, "", Theme.TEXT_DIM)
    private val content = FrameLayout(context)
    private val grid = buildGrid()
    private var selected: GameEntry? = null
    private var accessGranted = true

    val root: View = LinearLayout(context).apply {
        orientation = LinearLayout.VERTICAL
        setBackgroundColor(Theme.INK)
        addView(topBar())
        addView(content, LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, 0, 1f))
    }

    fun setStatus(text: String) {
        status.text = text
        emptyMessage.text = text
    }

    fun setAccessGranted(granted: Boolean) {
        accessGranted = granted
        if (adapter.count == 0) showEmpty()
    }

    /** Shows [games]; [preferredPath] (the last played game) is selected if present. */
    fun setGames(games: List<GameEntry>, preferredPath: String?) {
        adapter.games = games
        val pick = games.firstOrNull { it.path == preferredPath } ?: games.firstOrNull { it.path == selected?.path } ?: games.firstOrNull()
        if (pick == null) {
            selected = null
            showEmpty()
            return
        }
        showLibrary()
        select(pick)
    }

    /** Re-reads the hero summary, e.g. after settings were applied. */
    fun refreshSummary() {
        selected?.let { hero.bind(it, actions.summaryFor(it)) }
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
            setPadding(pad, context.dp(Theme.SPACE_M), pad, context.dp(Theme.SPACE_M))
            addView(Text.display(context, context.getString(com.kytyps5.android.R.string.app_name)))
            addView(status, LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f).apply {
                marginStart = context.dp(Theme.SPACE_L)
                marginEnd = context.dp(Theme.SPACE_M)
            })
            addView(Buttons.icon(context, "↻", "Rescan games") { actions.rescan() })
            addView(Buttons.secondary(context, "Settings") { actions.openSettings() }, LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT,
            ).apply { marginStart = context.dp(Theme.SPACE_S) })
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
            actions.openGameSettings(adapter.getItem(position) as GameEntry)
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
            orientation = if (wide) LinearLayout.HORIZONTAL else LinearLayout.VERTICAL
            val pad = context.dp(Theme.SPACE_L)
            setPadding(pad, pad, pad, 0)
        }
        body.addView(hero.root, if (wide) {
            LinearLayout.LayoutParams(context.dp(Theme.HERO_COVER + Theme.SPACE_M), ViewGroup.LayoutParams.WRAP_CONTENT)
        } else {
            LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT)
        })
        body.addView(grid, LinearLayout.LayoutParams(
            if (wide) 0 else ViewGroup.LayoutParams.MATCH_PARENT,
            if (wide) ViewGroup.LayoutParams.MATCH_PARENT else 0,
            1f,
        ).apply { if (wide) marginStart = context.dp(Theme.SPACE_L) else topMargin = context.dp(Theme.SPACE_M) })
        content.addView(body)
    }

    private fun showEmpty() {
        content.removeAllViews()
        detach(emptyMessage)
        val buttons = LinearLayout(context).apply {
            orientation = LinearLayout.VERTICAL
            if (!accessGranted) addView(Buttons.primary(context, "Grant all-files access") { actions.grantAccess() }, buttonParams())
            addView(Buttons.secondary(context, "Choose games folder") { actions.chooseFolder() }, buttonParams())
            addView(Buttons.secondary(context, "Rescan") { actions.rescan() }, buttonParams())
        }
        val card = Card.surface(
            context,
            Text.title(context, if (accessGranted) "No games found" else "Allow access to your games"),
            emptyMessage.apply { setPadding(0, context.dp(Theme.SPACE_S), 0, context.dp(Theme.SPACE_M)) },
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
        const val PRESS_ALPHA = 0x66FFFFFF
    }
}
