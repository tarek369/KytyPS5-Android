package com.kytyps5.android.library

import android.app.Activity
import android.app.Dialog
import android.view.ViewGroup
import android.widget.LinearLayout
import com.kytyps5.android.GameEntry
import com.kytyps5.android.ui.Buttons
import com.kytyps5.android.ui.ModalDialog
import com.kytyps5.android.ui.Theme
import com.kytyps5.android.ui.dp

/** Callbacks of the game options sheet (the Y button / ••• in the library, as in CapyPS5). */
class GameOptionActions(
    val play: () -> Unit,
    val settings: () -> Unit,
    /** Null when the game has no layout of its own to reset. */
    val resetLayout: (() -> Unit)?,
)

/** Per-game options: play, the game's own settings and resetting its touch layout. */
object GameOptionsDialog {
    fun show(activity: Activity, game: GameEntry, actions: GameOptionActions): Dialog {
        var dialog: Dialog? = null
        val column = LinearLayout(activity).apply { orientation = LinearLayout.VERTICAL }
        fun add(text: String, primary: Boolean = false, action: () -> Unit) {
            val button = if (primary) Buttons.primary(activity, text) { dialog?.dismiss(); action() }
            else Buttons.secondary(activity, text) { dialog?.dismiss(); action() }
            column.addView(button, LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT).apply {
                topMargin = activity.dp(Theme.SPACE_S)
            })
        }
        add("Play", primary = true, action = actions.play)
        add("Game settings", action = actions.settings)
        actions.resetLayout?.let { reset -> add("Reset controller layout", action = reset) }
        dialog = ModalDialog(activity, game.title).content(column).secondary("Close").show()
        return dialog
    }
}
