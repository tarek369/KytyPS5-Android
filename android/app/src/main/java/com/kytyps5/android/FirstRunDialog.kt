package com.kytyps5.android

import android.app.Activity
import android.app.Dialog
import com.kytyps5.android.ui.ModalDialog
import com.kytyps5.android.ui.Text
import com.kytyps5.android.ui.Theme

/** What the first-run prompt can do; implemented by the launcher. */
interface FirstRunActions {
    fun chooseFolder()
    fun useDefaultFolder()
    fun grantAccess()
}

/**
 * First start: asks where the games are. Choose opens the system folder picker (as CapyPS5's first
 * run does with its folder picker), Use default scans [defaultFolder] and the app folder.
 */
object FirstRunDialog {
    fun show(activity: Activity, defaultFolder: String, hasAccess: Boolean, actions: FirstRunActions, onDone: () -> Unit): Dialog {
        val text = buildString {
            append(activity.getString(R.string.app_name))
            append(" needs to know where your game dumps are. Pick a folder, or use ")
            append(defaultFolder)
            append(" and the app's own folder, which are scanned automatically.")
            if (!hasAccess) append("\n\nGames on shared storage also need all-files access.")
        }
        val dialog = ModalDialog(activity, "Where are your games?")
            .content(Text.body(activity, text, Theme.TEXT_DIM))
            .secondary("Not now")
        if (!hasAccess) dialog.secondary("Grant access") { actions.grantAccess() }
        return dialog
            .secondary("Use default folder") { actions.useDefaultFolder() }
            .primary("Choose folder") { actions.chooseFolder(); true }
            .onDismiss(onDone)
            .show()
    }
}
