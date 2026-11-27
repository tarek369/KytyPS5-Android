package com.kytyps5.android.library

import android.content.Context
import android.graphics.drawable.GradientDrawable
import android.view.Gravity
import android.view.View
import android.view.ViewGroup
import android.widget.BaseAdapter
import android.widget.FrameLayout
import android.widget.ImageView
import android.widget.LinearLayout
import android.widget.TextView
import com.kytyps5.android.GameEntry
import com.kytyps5.android.GameLibrary
import com.kytyps5.android.ui.Shapes
import com.kytyps5.android.ui.Text
import com.kytyps5.android.ui.Theme
import com.kytyps5.android.ui.dp

/**
 * Game cards (cover + title + title id) for the library grid. Cards are plain views: the
 * GridView's selector draws the focus ring for D-pad navigation, and the card whose game is
 * [selectedPath] carries a permanent accent frame.
 */
class GameCardAdapter(private val context: Context, private val covers: CoverLoader, private val coverPx: Int) : BaseAdapter() {

    var games: List<GameEntry> = emptyList()
        set(value) {
            field = value
            notifyDataSetChanged()
        }

    var selectedPath: String? = null
        set(value) {
            if (field == value) return
            field = value
            notifyDataSetChanged()
        }

    private class Holder(val frame: FrameLayout, val cover: ImageView, val placeholder: TextView, val title: TextView, val subtitle: TextView)

    override fun getCount(): Int = games.size
    override fun getItem(position: Int): GameEntry = games[position]
    override fun getItemId(position: Int): Long = games[position].path.hashCode().toLong()

    override fun getView(position: Int, convertView: View?, parent: ViewGroup?): View {
        val view = convertView ?: createCell()
        val holder = view.tag as Holder
        val game = games[position]
        holder.title.text = game.title
        holder.subtitle.text = subtitleOf(game)
        holder.placeholder.text = initials(game.title)
        holder.placeholder.visibility = View.GONE
        covers.load(game.icon, holder.cover) { holder.placeholder.visibility = View.VISIBLE }
        holder.frame.foreground = if (game.path == selectedPath) {
            Shapes.rounded(context, 0, Theme.RADIUS_M, Theme.ACCENT, Theme.FOCUS_BORDER)
        } else {
            null
        }
        return view
    }

    private fun createCell(): View {
        val cover = ImageView(context).apply { scaleType = ImageView.ScaleType.CENTER_CROP }
        val placeholder = Text.display(context, "").apply {
            gravity = Gravity.CENTER
            setTextColor(Theme.TEXT_DIM)
        }
        val frame = FrameLayout(context).apply {
            background = Shapes.rounded(context, Theme.RAISED, Theme.RADIUS_M)
            clipToOutline = true
            addView(cover, FrameLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT))
            addView(placeholder, FrameLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT))
        }
        val title = Text.body(context, "").apply {
            typeface = Theme.BODY_MEDIUM
            maxLines = 2
            ellipsize = android.text.TextUtils.TruncateAt.END
        }
        val subtitle = Text.oneLine(Text.description(context, ""))
        val cell = LinearLayout(context).apply {
            orientation = LinearLayout.VERTICAL
            val pad = context.dp(Theme.SPACE_S)
            setPadding(pad, pad, pad, pad)
            addView(frame, LinearLayout.LayoutParams(coverPx, coverPx))
            addView(title, LinearLayout.LayoutParams(coverPx, ViewGroup.LayoutParams.WRAP_CONTENT).apply {
                topMargin = context.dp(Theme.SPACE_S)
            })
            addView(subtitle, LinearLayout.LayoutParams(coverPx, ViewGroup.LayoutParams.WRAP_CONTENT))
        }
        cell.tag = Holder(frame, cover, placeholder, title, subtitle)
        return cell
    }

    private fun subtitleOf(game: GameEntry): String =
        game.titleId ?: if (game.folder.isFile) GameLibrary.imageLabel(game.folder) else ""

    private fun initials(title: String): String =
        title.split(' ', '-', '_').filter { it.isNotBlank() }.take(2).joinToString("") { it.take(1).uppercase() }
}
