package com.kytyps5.android.ui

import android.app.Activity
import android.app.Dialog
import android.graphics.drawable.ColorDrawable
import android.view.Gravity
import android.view.KeyEvent
import android.view.View
import android.view.ViewGroup
import android.view.Window
import android.widget.LinearLayout
import android.widget.ScrollView

/** Themed dialog: title, scrolling content and a button row built from [Buttons], so it matches the rest of the launcher. */
class ModalDialog(private val activity: Activity, private val title: String) {
    private var content: View? = null
    private val actions = mutableListOf<(Dialog) -> View>()
    private var dismissed: () -> Unit = {}

    fun content(view: View) = apply { content = view }

    fun primary(text: String, onClick: (Dialog) -> Boolean) = apply {
        actions += { dialog -> Buttons.primary(activity, text) { if (onClick(dialog)) dialog.dismiss() } }
    }

    fun secondary(text: String, onClick: (Dialog) -> Unit = {}) = apply {
        actions += { dialog -> Buttons.secondary(activity, text) { onClick(dialog); dialog.dismiss() } }
    }

    /** Runs when the dialog closes by any route (button, Back, controller B or tapping outside). */
    fun onDismiss(block: () -> Unit) = apply { dismissed = block }

    fun show(): Dialog {
        val dialog = Dialog(activity, android.R.style.Theme_DeviceDefault_Dialog_NoActionBar)
        dialog.requestWindowFeature(Window.FEATURE_NO_TITLE)
        dialog.setContentView(build(dialog))
        dialog.window?.apply {
            setBackgroundDrawable(ColorDrawable(0))
            val width = (activity.resources.displayMetrics.widthPixels * WIDTH_FRACTION).toInt()
            setLayout(minOf(width, activity.dp(Theme.PANEL_MAX_WIDTH)), ViewGroup.LayoutParams.WRAP_CONTENT)
        }
        // A dialog window gets key events itself: B and Escape close it like Back does (CapyPS5 treats B as Back everywhere).
        dialog.setOnKeyListener { d, keyCode, event ->
            val closes = keyCode == KeyEvent.KEYCODE_BUTTON_B || keyCode == KeyEvent.KEYCODE_ESCAPE
            if (closes && event.action == KeyEvent.ACTION_UP) d.dismiss()
            closes
        }
        dialog.setOnDismissListener { dismissed() }
        dialog.show()
        return dialog
    }

    private fun build(dialog: Dialog): View {
        val buttons = LinearLayout(activity).apply {
            gravity = Gravity.END
            actions.forEachIndexed { index, make ->
                addView(make(dialog), LinearLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT).apply {
                    if (index > 0) marginStart = activity.dp(Theme.SPACE_S)
                })
            }
        }
        val body = ScrollView(activity).apply { content?.let { addView(it) } }
        return LinearLayout(activity).apply {
            orientation = LinearLayout.VERTICAL
            background = Shapes.rounded(activity, Theme.PANEL, Theme.RADIUS_L, Theme.LINE, Theme.BORDER)
            val pad = activity.dp(Theme.SPACE_L)
            setPadding(pad, pad, pad, pad)
            addView(Text.title(activity, title))
            addView(body, LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, 0, 1f).apply {
                topMargin = activity.dp(Theme.SPACE_M)
                bottomMargin = activity.dp(Theme.SPACE_M)
            })
            addView(buttons)
        }
    }

    companion object {
        private const val WIDTH_FRACTION = 0.9f

        fun message(activity: Activity, title: String, text: String, button: String = "OK") {
            ModalDialog(activity, title)
                .content(Text.body(activity, text, Theme.TEXT_DIM))
                .primary(button) { true }
                .show()
        }
    }
}
