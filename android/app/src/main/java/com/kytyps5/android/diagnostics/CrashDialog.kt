package com.kytyps5.android.diagnostics

import android.app.Activity
import android.app.Dialog
import android.content.ActivityNotFoundException
import android.widget.LinearLayout
import android.widget.TextView
import com.kytyps5.android.ui.ModalDialog
import com.kytyps5.android.ui.Text
import com.kytyps5.android.ui.Theme
import com.kytyps5.android.ui.dp

/**
 * "The game closed because of an error": the error text from the emulator log with Save log (a zip in
 * Downloads/KytyPS5), Share and Close. Closing clears the run marker so the report is shown once.
 * Same shape as CapyPS5's crash dialog (github.com/Ghael-V/CapyPS5, GPL-2.0).
 */
object CrashDialog {
    fun show(activity: Activity, reports: CrashReports, finding: CrashFinding): Dialog {
        val result = Text.description(activity, "").apply { setPadding(0, activity.dp(Theme.SPACE_M), 0, 0) }
        val content = LinearLayout(activity).apply {
            orientation = LinearLayout.VERTICAL
            addView(Text.body(activity, "${finding.run.title}: ${finding.error.title}", Theme.TEXT))
            addView(errorText(activity, finding))
            addView(result)
        }
        return ModalDialog(activity, "The game closed because of an error")
            .titleColor(Theme.DANGER)
            .content(content)
            .primary("Save log") { save(reports, finding, result); false }
            .primary("Share") { share(activity, reports, finding, result); false }
            .secondary("Close")
            .onDismiss { reports.dismiss() }
            .show()
    }

    private fun errorText(activity: Activity, finding: CrashFinding): TextView =
        Text.mono(activity, finding.error.text, Theme.TEXT_DIM).apply { setPadding(0, activity.dp(Theme.SPACE_S), 0, 0) }

    private fun save(reports: CrashReports, finding: CrashFinding, result: TextView) {
        reports.saveToDownloads(finding).fold(
            onSuccess = { result.setTextColor(Theme.GOOD); result.text = "Saved to $it" },
            onFailure = { result.setTextColor(Theme.DANGER); result.text = "Could not save the log: ${it.message}" },
        )
    }

    private fun share(activity: Activity, reports: CrashReports, finding: CrashFinding, result: TextView) {
        reports.shareIntent(finding).fold(
            onSuccess = {
                try {
                    activity.startActivity(it)
                } catch (e: ActivityNotFoundException) {
                    result.setTextColor(Theme.DANGER)
                    result.text = "No app on this device can receive the report."
                }
            },
            onFailure = { result.setTextColor(Theme.DANGER); result.text = "Could not prepare the report: ${it.message}" },
        )
    }
}
