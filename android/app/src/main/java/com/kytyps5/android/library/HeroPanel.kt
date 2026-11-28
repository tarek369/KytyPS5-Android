package com.kytyps5.android.library

import android.content.Context
import android.graphics.Color
import android.graphics.drawable.GradientDrawable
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
import com.kytyps5.android.ui.Text
import com.kytyps5.android.ui.Theme
import com.kytyps5.android.ui.dp

/**
 * The selected game as a banner: its key art (PIC1/PIC0/icon from sce_sys) fading into the night
 * background, the title, what it will launch with, a PLAY button and a ••• button for the game
 * options. The layout follows CapyPS5's home hero (github.com/Ghael-V/CapyPS5, GPL-2.0).
 */
class HeroPanel(
    private val context: Context,
    private val art: CoverLoader,
    private val compact: Boolean,
    onPlay: () -> Unit,
    onOptions: () -> Unit,
) {
    private val artView = ImageView(context).apply { scaleType = ImageView.ScaleType.CENTER_CROP }
    private val title = Text.display(context, "").apply {
        maxLines = TITLE_LINES
        ellipsize = android.text.TextUtils.TruncateAt.END
        if (compact) textSize = Theme.TEXT_TITLE
    }
    private val meta = Text.oneLine(Text.description(context, ""))
    private val summary = Text.description(context, "")
    val playButton: TextView = Buttons.primary(context, "Play", onPlay).apply {
        textSize = Theme.TEXT_TITLE
        minHeight = context.dp(PLAY_HEIGHT)
        minWidth = context.dp(PLAY_WIDTH)
    }
    val optionsButton: TextView = Buttons.icon(context, "•••", "Game options", onOptions).apply { minHeight = context.dp(PLAY_HEIGHT) }

    val root: View = FrameLayout(context).apply {
        background = GradientDrawable().apply { setColor(Theme.PANEL); cornerRadius = context.dp(Theme.RADIUS_L).toFloat() }
        clipToOutline = true
        addView(artView, FrameLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT))
        addView(scrim(), FrameLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT))
        addView(texts(), FrameLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT, Gravity.BOTTOM))
        minimumHeight = context.dp(if (compact) COMPACT_HEIGHT else BANNER_HEIGHT)
    }

    fun bind(game: GameEntry, summaryText: String) {
        title.text = game.title
        meta.text = listOfNotNull(game.titleId, GameLibrary.imageLabel(game.folder).ifEmpty { null }).joinToString("  ")
        summary.text = summaryText
        art.load(game.heroArt, artView) { artView.setImageDrawable(null) }
    }

    /** Dark from the left and bottom so the text stays readable over any art. */
    private fun scrim() = View(context).apply {
        background = GradientDrawable(GradientDrawable.Orientation.LEFT_RIGHT, intArrayOf(Theme.INK, Color.argb(SCRIM_MID, 10, 13, 19), Color.TRANSPARENT))
    }

    private fun texts() = LinearLayout(context).apply {
        orientation = LinearLayout.VERTICAL
        val pad = context.dp(Theme.SPACE_L)
        setPadding(pad, pad, pad, pad)
        addView(title)
        addView(meta, spaced(Theme.SPACE_XS))
        addView(summary, spaced(Theme.SPACE_XS))
        val buttons = LinearLayout(context).apply {
            addView(playButton, LinearLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT))
            addView(optionsButton, LinearLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT).apply {
                marginStart = context.dp(Theme.SPACE_S)
            })
        }
        addView(buttons, spaced(Theme.SPACE_M))
    }

    private fun spaced(topDp: Int) = LinearLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT).apply {
        topMargin = context.dp(topDp)
    }

    private companion object {
        const val TITLE_LINES = 2
        const val PLAY_HEIGHT = 64
        const val PLAY_WIDTH = 160
        const val BANNER_HEIGHT = 230
        const val COMPACT_HEIGHT = 190
        const val SCRIM_MID = 170
    }
}
