package com.kytyps5.android.library

import android.content.Context
import android.text.TextUtils
import android.view.View
import android.view.ViewGroup
import android.widget.LinearLayout
import android.widget.TextView
import com.kytyps5.android.GameEntry
import com.kytyps5.android.GameLibrary
import com.kytyps5.android.R
import com.kytyps5.android.ui.Buttons
import com.kytyps5.android.ui.Text
import com.kytyps5.android.ui.Theme
import com.kytyps5.android.ui.dp

/**
 * Bottom-left details of the selected game, as in CapyPS5's home screen: a 30 sp title, a grey line with
 * title id, image type and what it will launch with, then the white Play pill and the round ••• button
 * for the game options.
 */
class HeroPanel(
    private val context: Context,
    private val compact: Boolean,
    onPlay: () -> Unit,
    onOptions: () -> Unit,
) {
    private val title = Text.display(context, "").apply {
        maxLines = 1
        ellipsize = TextUtils.TruncateAt.END
        if (compact) textSize = TITLE_COMPACT_SP
    }
    private val meta: TextView = Text.body(context, "", Theme.TEXT_DIM).apply { maxLines = META_LINES; ellipsize = TextUtils.TruncateAt.END }
    val playButton: TextView = Buttons.play(context, "Play", onPlay)
    val optionsButton: TextView = Buttons.icon(context, R.drawable.ic_more, "Game options", onOptions)

    val root: View = LinearLayout(context).apply {
        orientation = LinearLayout.VERTICAL
        addView(title)
        addView(meta, spaced(Theme.SPACE_XS))
        val buttons = LinearLayout(context).apply {
            addView(playButton, LinearLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT))
            addView(optionsButton, LinearLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT).apply {
                marginStart = context.dp(10)
            })
        }
        addView(buttons, spaced(14))
    }

    fun bind(game: GameEntry, summaryText: String) {
        title.text = game.title
        meta.text = listOfNotNull(
            game.titleId,
            GameLibrary.imageLabel(game.folder).ifEmpty { null },
            summaryText.ifEmpty { null },
        ).joinToString("  ·  ")
    }

    private fun spaced(topDp: Int) = LinearLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT).apply {
        topMargin = context.dp(topDp)
    }

    private companion object {
        const val TITLE_COMPACT_SP = 24f
        const val META_LINES = 2
    }
}
