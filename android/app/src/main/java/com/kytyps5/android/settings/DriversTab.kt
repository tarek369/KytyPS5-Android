package com.kytyps5.android.settings

import android.view.View
import android.widget.LinearLayout
import com.kytyps5.android.LauncherSettings
import com.kytyps5.android.ui.Buttons
import com.kytyps5.android.ui.Card
import com.kytyps5.android.ui.ModalDialog
import com.kytyps5.android.ui.OptionRow
import com.kytyps5.android.ui.Theme
import com.kytyps5.android.ui.dp
import com.kytyps5.android.ui.isWide

/** Pick the Vulkan driver, and download, import or remove custom ones. */
object DriversTab {
    fun build(env: TabEnv): View = LinearLayout(env.activity).apply {
        orientation = LinearLayout.VERTICAL
        val activity = env.activity
        val controller = env.host.drivers
        val selected = env.draft.driverId
        val globalName = controller.nameOf(env.settings.gpuDriverId)
        val list = LinearLayout(activity).apply { orientation = LinearLayout.VERTICAL }
        fun addChoice(id: String?, title: String, detail: String) {
            list.addView(
                Card.choice(activity, title, detail, selected == id) {
                    env.edit { it.copy(driverId = id) }
                    env.rebuild()
                },
                spacedParams(activity),
            )
        }
        if (env.isGame) addChoice(null, "Use global driver", globalName)
        addChoice(LauncherSettings.SYSTEM_DRIVER, "System driver", "The Vulkan driver that came with this device.")
        controller.list().forEach { addChoice(it.id, it.label, it.author.ifBlank { it.description }) }
        addView(
            OptionRow.option(
                activity, "GPU driver",
                "A custom driver such as Turnip can fix graphics bugs. If one stops the game from starting twice in a row, the launcher switches back to the system driver.",
                list,
            ),
        )
        addView(OptionRow.sectionHeader(activity, "Manage drivers"))
        addView(actions(env))
        addView(
            OptionRow.note(activity, "Imported drivers are checked first: arm64 library, 16 KiB page alignment and an Android (not desktop Linux or Windows) build.").apply {
                setPadding(0, activity.dp(Theme.SPACE_M), 0, 0)
            },
        )
    }

    private fun actions(env: TabEnv): View {
        val activity = env.activity
        val controller = env.host.drivers
        val buttons = listOf(
            Buttons.secondary(activity, "Download drivers") {
                controller.openBrowser { driver, useNow ->
                    if (useNow) env.edit { it.copy(driverId = driver.id) }
                    env.rebuild()
                }
            },
            Buttons.secondary(activity, "Import zip") {
                controller.openPicker { driver ->
                    env.edit { it.copy(driverId = driver.id) }
                    env.rebuild()
                }
            },
            Buttons.danger(activity, "Remove driver") { confirmRemove(env) },
        )
        val horizontal = activity.isWide()
        return LinearLayout(activity).apply {
            orientation = if (horizontal) LinearLayout.HORIZONTAL else LinearLayout.VERTICAL
            buttons.forEach { addView(it, spacedParams(activity, horizontal)) }
        }
    }

    private fun confirmRemove(env: TabEnv) {
        val activity = env.activity
        val drivers = env.host.drivers.list()
        if (drivers.isEmpty()) {
            ModalDialog.message(activity, "Remove driver", "No custom drivers are installed.")
            return
        }
        val list = LinearLayout(activity).apply { orientation = LinearLayout.VERTICAL }
        val dialog = ModalDialog(activity, "Remove which driver?")
        drivers.forEach { driver ->
            list.addView(Card.choice(activity, driver.label, driver.author, selected = false) {
                env.host.drivers.remove(driver)
                if (env.draft.driverId == driver.id) {
                    env.edit { it.copy(driverId = if (env.isGame) null else LauncherSettings.SYSTEM_DRIVER) }
                }
                env.rebuild()
            }, spacedParams(activity))
        }
        dialog.content(list).secondary("Close").show()
    }

    private fun spacedParams(context: android.content.Context, horizontal: Boolean = false) =
        LinearLayout.LayoutParams(
            if (horizontal) LinearLayout.LayoutParams.WRAP_CONTENT else LinearLayout.LayoutParams.MATCH_PARENT,
            LinearLayout.LayoutParams.WRAP_CONTENT,
        ).apply {
            topMargin = context.dp(Theme.SPACE_S)
            if (horizontal) marginEnd = context.dp(Theme.SPACE_S)
        }
}
