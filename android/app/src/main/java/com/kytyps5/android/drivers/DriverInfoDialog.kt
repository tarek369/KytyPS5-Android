package com.kytyps5.android.drivers

import android.app.Activity
import android.view.View
import android.widget.LinearLayout
import com.kytyps5.android.GpuDriver
import com.kytyps5.android.ui.ModalDialog
import com.kytyps5.android.ui.OptionRow
import com.kytyps5.android.ui.Text
import com.kytyps5.android.ui.Theme
import com.kytyps5.android.ui.dp
import java.io.File

/** What the user can do with one installed driver from its info dialog. */
class DriverActions(
    val useGlobally: () -> Unit,
    /** Null outside a game's settings. */
    val useForGame: (() -> Unit)?,
    val delete: () -> Unit,
)

/** Details of an installed driver plus set-as-global, set-for-this-game and delete. */
object DriverInfoDialog {
    fun show(activity: Activity, driver: GpuDriver, actions: DriverActions) {
        val dialog = ModalDialog(activity, driver.label).content(details(activity, driver))
        dialog.secondary("Delete") { confirmDelete(activity, driver, actions.delete) }
        actions.useForGame?.let { forGame -> dialog.secondary("Use for this game") { forGame() } }
        dialog.primary("Use for all games") { actions.useGlobally(); true }.show()
    }

    private fun details(activity: Activity, driver: GpuDriver): View = LinearLayout(activity).apply {
        orientation = LinearLayout.VERTICAL
        fun line(title: String, value: String) {
            if (value.isBlank()) return
            addView(Text.option(activity, title).apply { setPadding(0, activity.dp(Theme.SPACE_S), 0, 0) })
            addView(Text.body(activity, value, Theme.TEXT_DIM))
        }
        line("Name", driver.name)
        line("Version", driver.driverVersion)
        line("Author", driver.author)
        line("Description", driver.description)
        line("Library", driver.libraryName)
        line("Size on disk", DriverRows.megabytes(sizeOf(driver.directory)))
        addView(OptionRow.note(activity, driver.directory.path).apply { setPadding(0, activity.dp(Theme.SPACE_M), 0, 0) })
    }

    private fun confirmDelete(activity: Activity, driver: GpuDriver, delete: () -> Unit) {
        ModalDialog(activity, "Delete ${driver.label}?")
            .content(Text.body(activity, "The driver is removed from this device. Games that used it fall back to the system driver.", Theme.TEXT_DIM))
            .secondary("Keep it")
            .primary("Delete") { delete(); true }
            .show()
    }

    private fun sizeOf(dir: File): Long = dir.walkTopDown().filter { it.isFile }.sumOf { it.length() }
}
