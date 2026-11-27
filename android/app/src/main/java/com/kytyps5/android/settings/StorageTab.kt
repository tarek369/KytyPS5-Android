package com.kytyps5.android.settings

import android.view.View
import android.widget.LinearLayout
import com.kytyps5.android.diagnostics.DebugSwitches
import com.kytyps5.android.ui.Buttons
import com.kytyps5.android.ui.OptionRow
import com.kytyps5.android.ui.Text
import com.kytyps5.android.ui.Theme
import com.kytyps5.android.ui.dp
import com.kytyps5.android.ui.isWide

/** Games folder, storage permission, debug switches and log export. */
object StorageTab {
    fun build(env: TabEnv): View = LinearLayout(env.activity).apply {
        orientation = LinearLayout.VERTICAL
        val activity = env.activity
        val host = env.host
        addView(OptionRow.option(activity, "Games folder", "Where KytyPS5 looks for game dumps (up to three folders deep).", folderControl(env)))
        addView(OptionRow.option(activity, "All-files access", accessText(host.hasAllFilesAccess()), accessControl(env)))
        addView(OptionRow.sectionHeader(activity, "Diagnostics"))
        addView(OptionRow.option(activity, "Debug switches", switchesSummary(host.debugSwitches()), switchesControl(env)))
        addView(OptionRow.option(
            activity, "Game log",
            "Share the log of the last game run (_kyty.txt) from this device, for example to report a bug.",
            Buttons.secondary(activity, "Export game log") { host.exportLog() },
        ))
    }

    private fun folderControl(env: TabEnv): View {
        val activity = env.activity
        val path = Text.mono(activity, env.host.gamesRoot(), Theme.TEXT).apply {
            setPadding(0, 0, 0, activity.dp(Theme.SPACE_S))
        }
        return LinearLayout(activity).apply {
            orientation = LinearLayout.VERTICAL
            addView(path)
            addView(row(activity, Buttons.secondary(activity, "Choose folder") { env.host.chooseGamesFolder() },
                Buttons.secondary(activity, "Rescan") { env.host.rescanGames() }))
        }
    }

    private fun accessText(granted: Boolean) =
        if (granted) "Granted. The launcher can read games on shared storage."
        else "Not granted. Games live on shared storage, so the launcher needs this to find them."

    private fun accessControl(env: TabEnv): View =
        if (env.host.hasAllFilesAccess()) OptionRow.note(env.activity, "Nothing to do.", Theme.ACCENT)
        else Buttons.primary(env.activity, "Grant all-files access") { env.host.grantAllFilesAccess() }

    private fun switchesSummary(text: String): String {
        val count = DebugSwitches.parse(text).vars.size
        return if (count == 0) "Extra environment variables for every game, such as TU_DEBUG. None set."
        else "Extra environment variables for every game, such as TU_DEBUG. $count set."
    }

    private fun switchesControl(env: TabEnv): View = Buttons.secondary(env.activity, "Edit debug switches") {
        DebugSwitchesDialog.show(env.activity, env.host.debugSwitches()) {
            env.host.saveDebugSwitches(it)
            env.rebuild()
        }
    }

    private fun row(activity: android.app.Activity, first: View, second: View): View = LinearLayout(activity).apply {
        orientation = if (activity.isWide()) LinearLayout.HORIZONTAL else LinearLayout.VERTICAL
        val horizontal = orientation == LinearLayout.HORIZONTAL
        listOf(first, second).forEach {
            addView(it, LinearLayout.LayoutParams(
                if (horizontal) LinearLayout.LayoutParams.WRAP_CONTENT else LinearLayout.LayoutParams.MATCH_PARENT,
                LinearLayout.LayoutParams.WRAP_CONTENT,
            ).apply {
                if (horizontal) marginEnd = activity.dp(Theme.SPACE_S) else bottomMargin = activity.dp(Theme.SPACE_S)
            })
        }
    }
}
