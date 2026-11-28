package com.kytyps5.android.library

import android.animation.ValueAnimator
import android.content.Context
import android.graphics.Color
import android.text.TextUtils
import android.view.Gravity
import android.view.View
import android.view.ViewGroup
import android.widget.FrameLayout
import android.widget.HorizontalScrollView
import android.widget.ImageView
import android.widget.LinearLayout
import android.widget.TextView
import com.kytyps5.android.GameEntry
import com.kytyps5.android.ui.Shapes
import com.kytyps5.android.ui.Text
import com.kytyps5.android.ui.Theme
import com.kytyps5.android.ui.dp

/**
 * CapyPS5's "Games" row: square cover tiles in a horizontal strip over the key art. The selected tile
 * grows from 88 dp to 128 dp with a white 3 dp border and its name sits underneath; the strip scrolls
 * once the selection passes the third slot. Selection follows focus (D-pad, stick or touch).
 */
class GameTileRow(
    private val context: Context,
    private val covers: CoverLoader,
    private val onFocused: (GameEntry) -> Unit,
    private val onActivated: (GameEntry) -> Unit,
    private val onLongPressed: (GameEntry) -> Unit,
) {
    private class Tile(val game: GameEntry, val view: FrameLayout)

    private val small = context.dp(Theme.TILE_SMALL)
    private val large = context.dp(Theme.TILE_SELECTED)
    private val gap = context.dp(Theme.TILE_GAP)
    private val strip = LinearLayout(context).apply {
        orientation = LinearLayout.HORIZONTAL
        // Room after the last tile so the selection can reach the third slot.
        setPadding(0, context.dp(Theme.TILE_BORDER), (context.resources.displayMetrics.widthPixels * END_SPACE).toInt(), context.dp(Theme.TILE_BORDER))
    }
    private val scroller = HorizontalScrollView(context).apply {
        isHorizontalScrollBarEnabled = false
        overScrollMode = View.OVER_SCROLL_NEVER
        clipToPadding = false
        addView(strip)
    }
    private val name: TextView = Text.oneLine(Text.option(context, "")).apply { setPadding(0, context.dp(Theme.SPACE_XS), 0, 0) }
    private var tiles: List<Tile> = emptyList()
    private var selectedPath: String? = null

    val root: View = LinearLayout(context).apply {
        orientation = LinearLayout.VERTICAL
        addView(scroller, LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, large + context.dp(Theme.TILE_BORDER * 2)))
        addView(name)
    }

    fun setGames(games: List<GameEntry>) {
        strip.removeAllViews()
        selectedPath = null
        tiles = games.map { game -> Tile(game, tileView(game)) }
        tiles.forEach { strip.addView(it.view, LinearLayout.LayoutParams(small, small).apply { marginEnd = gap }) }
    }

    /** Marks [path] as the selected game: its tile grows and the strip scrolls to keep it in the third slot. */
    fun select(path: String?) {
        if (path == selectedPath) return
        selectedPath = path
        val index = tiles.indexOfFirst { it.game.path == path }
        name.text = tiles.getOrNull(index)?.game?.title.orEmpty()
        tiles.forEach { tile ->
            val on = tile.game.path == path
            resize(tile.view, if (on) large else small)
            tile.view.foreground = Shapes.rounded(
                context, Color.TRANSPARENT, Theme.RADIUS_TILE,
                if (on) Theme.FOCUS_RING else Theme.LINE, if (on) Theme.TILE_BORDER else Theme.BORDER,
            )
        }
        if (index >= 0) scroller.smoothScrollTo(((index - LEADING_TILES).coerceAtLeast(0)) * (small + gap), 0)
    }

    fun focusSelected() {
        tiles.firstOrNull { it.game.path == selectedPath }?.view?.requestFocus()
    }

    private fun resize(view: View, target: Int) {
        val params = view.layoutParams
        if (params.width == target) return
        ValueAnimator.ofInt(params.width, target).apply {
            duration = Theme.TILE_ANIM_MS
            addUpdateListener {
                val size = it.animatedValue as Int
                params.width = size
                params.height = size
                view.layoutParams = params
            }
            start()
        }
    }

    private fun tileView(game: GameEntry): FrameLayout {
        val cover = ImageView(context).apply { scaleType = ImageView.ScaleType.CENTER_CROP }
        val placeholder = TextView(context).apply {
            text = game.title
            textSize = Theme.TEXT_SECTION
            setTextColor(Theme.TEXT_DIM)
            gravity = Gravity.CENTER
            maxLines = 3
            ellipsize = TextUtils.TruncateAt.END
            setPadding(context.dp(Theme.SPACE_S), 0, context.dp(Theme.SPACE_S), 0)
            visibility = View.GONE
        }
        return FrameLayout(context).apply {
            background = Shapes.rounded(context, Theme.RAISED, Theme.RADIUS_TILE)
            clipToOutline = true
            isFocusable = true
            isClickable = true
            defaultFocusHighlightEnabled = false
            contentDescription = game.title
            addView(cover, FrameLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT))
            addView(placeholder, FrameLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT))
            covers.load(game.icon, cover) { placeholder.visibility = View.VISIBLE }
            setOnClickListener { if (game.path == selectedPath) onActivated(game) else onFocused(game) }
            setOnLongClickListener { onLongPressed(game); true }
            setOnFocusChangeListener { _, hasFocus -> if (hasFocus && game.path != selectedPath) onFocused(game) }
        }
    }

    private companion object {
        /** Tiles kept to the left of the selection while scrolling. */
        const val LEADING_TILES = 2
        const val END_SPACE = 0.6f
    }
}
