package com.kytyps5.android.settings

import android.view.View
import android.widget.LinearLayout
import com.kytyps5.android.diagnostics.DebugSwitches
import com.kytyps5.android.ui.Buttons
import com.kytyps5.android.ui.OptionRow
import com.kytyps5.android.ui.Theme

/** Storage permission, debug switches and log export. */
object StorageTab {
    fun build(env: TabEnv): View = LinearLayout(env.activity).apply {
        orientation = LinearLayout.VERTICAL
        val activity = env.activity
        val host = env.host
        addView(OptionRow.option(activity, "All-files access", accessText(host.hasAllFilesAccess()), accessControl(env)))
        addView(OptionRow.sectionHeader(activity, "Diagnostics"))
        addView(OptionRow.option(activity, "Debug switches", switchesSummary(host.debugSwitches()), switchesControl(env)))
        addView(OptionRow.option(
            activity, "Game log",
            "Share the log of the last game run (_kyty.txt) from this device, for example to report a bug.",
            Buttons.secondary(activity, "Export game log") { host.exportLog() },
        ))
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
}
