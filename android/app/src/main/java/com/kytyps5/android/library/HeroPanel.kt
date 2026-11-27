package com.kytyps5.android.library

import android.content.Context
import android.view.Gravity
import android.view.View
import android.view.ViewGroup
import android.widget.FrameLayout
import android.widget.ImageView
import android.widget.LinearLayout
import android.widget.TextView
import com.kytyps5.android.GameEntry
import com.kytyps5.android.GameLibrary
import com.kytyps5.android.ui.Buttons
import com.kytyps5.android.ui.Shapes
import com.kytyps5.android.ui.Text
import com.kytyps5.android.ui.Theme
import com.kytyps5.android.ui.dp

/**
 * The selected game, large: cover, title, what it will launch with, and the PLAY button. On wide
 * screens it is a column beside the grid; on phones ([compact]) the cover sits left of the text.
 */
class HeroPanel(
    private val context: Context,
    private val covers: CoverLoader,
    private val compact: Boolean,
    onPlay: () -> Unit,
    onSettings: () -> Unit,
) {
    private val cover = ImageView(context).apply { scaleType = ImageView.ScaleType.CENTER_CROP }
    private val placeholder = Text.display(context, "").apply { gravity = Gravity.CENTER; setTextColor(Theme.TEXT_DIM) }
    private val title = Text.display(context, "").apply { maxLines = TITLE_LINES; ellipsize = android.text.TextUtils.TruncateAt.END }
    private val meta = Text.oneLine(Text.description(context, ""))
    private val summary = Text.description(context, "")
    val playButton: TextView = Buttons.primary(context, "Play", onPlay).apply { textSize = Theme.TEXT_TITLE; minHeight = context.dp(PLAY_HEIGHT) }
    private val settingsButton = Buttons.secondary(context, "Game settings", onSettings)

    init {
        if (compact) title.textSize = Theme.TEXT_TITLE
    }

    val root: View = if (compact) compactLayout() else columnLayout()

    fun bind(game: GameEntry, summaryText: String) {
        title.text = game.title
        meta.text = listOfNotNull(game.titleId, GameLibrary.imageLabel(game.folder).ifEmpty { null }).joinToString("  ")
        summary.text = summaryText
        placeholder.text = game.title.split(' ', '-', '_').filter { it.isNotBlank() }.take(2).joinToString("") { it.take(1).uppercase() }
        placeholder.visibility = View.GONE
        covers.load(game.icon, cover) { placeholder.visibility = View.VISIBLE }
    }

    private fun coverFrame(sizeDp: Int) = FrameLayout(context).apply {
        background = Shapes.rounded(context, Theme.RAISED, Theme.RADIUS_L)
        clipToOutline = true
        addView(cover, FrameLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT))
        addView(placeholder, FrameLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT))
        layoutParams = LinearLayout.LayoutParams(context.dp(sizeDp), context.dp(sizeDp))
    }

    private fun columnLayout() = LinearLayout(context).apply {
        orientation = LinearLayout.VERTICAL
        addView(coverFrame(Theme.HERO_COVER))
        addView(title, spaced(Theme.SPACE_M))
        addView(meta, spaced(Theme.SPACE_XS))
        addView(summary, spaced(Theme.SPACE_S))
        addView(playButton, LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT).apply {
            topMargin = context.dp(Theme.SPACE_L)
        })
        addView(settingsButton, LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT).apply {
            topMargin = context.dp(Theme.SPACE_S)
        })
    }

    private fun compactLayout() = LinearLayout(context).apply {
        orientation = LinearLayout.HORIZONTAL
        val texts = LinearLayout(context).apply {
            orientation = LinearLayout.VERTICAL
            addView(title)
            addView(meta, spaced(Theme.SPACE_XS))
            addView(summary, spaced(Theme.SPACE_XS))
            val buttons = LinearLayout(context).apply {
                addView(playButton, LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f))
                addView(settingsButton, LinearLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT).apply {
                    marginStart = context.dp(Theme.SPACE_S)
                })
            }
            addView(buttons, spaced(Theme.SPACE_M))
        }
        addView(coverFrame(COMPACT_COVER))
        addView(texts, LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f).apply {
            marginStart = context.dp(Theme.SPACE_M)
        })
    }

    private fun spaced(topDp: Int) = LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT).apply {
        topMargin = context.dp(topDp)
    }

    private companion object {
        const val TITLE_LINES = 3
        const val PLAY_HEIGHT = 72
        const val COMPACT_COVER = 132
    }
}
