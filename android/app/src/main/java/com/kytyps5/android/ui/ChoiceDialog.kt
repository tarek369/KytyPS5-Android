package com.kytyps5.android.ui

import android.app.Activity
import android.app.Dialog
import android.widget.LinearLayout

/** "Pick one" dialog opened by a settings row: a list of rows, the current one highlighted in blue. */
object ChoiceDialog {
    fun show(activity: Activity, title: String, labels: List<String>, selected: Int, onPick: (Int) -> Unit): Dialog {
        val list = LinearLayout(activity).apply { orientation = LinearLayout.VERTICAL }
        var dialog: Dialog? = null
        labels.forEachIndexed { index, label ->
            list.addView(Card.choice(activity, label, "", index == selected) {
                dialog?.dismiss()
                onPick(index)
            })
        }
        dialog = ModalDialog(activity, title).content(list).secondary("Close").show()
        return dialog
    }
}
