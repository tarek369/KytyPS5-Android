package com.kytyps5.android.settings

import android.content.Context
import android.view.Gravity
import android.view.View
import android.widget.LinearLayout
import com.kytyps5.android.GpuDriver
import com.kytyps5.android.LauncherSettings
import com.kytyps5.android.drivers.DriverActions
import com.kytyps5.android.drivers.DriverInfoDialog
import com.kytyps5.android.drivers.DriverTarget
import com.kytyps5.android.ui.Buttons
import com.kytyps5.android.ui.Card
import com.kytyps5.android.ui.OptionRow
import com.kytyps5.android.ui.Theme
import com.kytyps5.android.ui.dp
import com.kytyps5.android.ui.isWide

/** Pick the Vulkan driver; download, import, inspect, set as global or per game, or delete custom ones. */
object DriversTab {
    fun build(env: TabEnv): View = LinearLayout(env.activity).apply {
        orientation = LinearLayout.VERTICAL
        val activity = env.activity
        val controller = env.host.drivers
        val selected = env.draft.driverId
        val list = LinearLayout(activity).apply { orientation = LinearLayout.VERTICAL }
        fun addChoice(id: String?, title: String, detail: String, driver: GpuDriver? = null) {
            val choice = Card.choice(activity, title, detail, selected == id) {
                env.edit { it.copy(driverId = id) }
                env.rebuild()
            }
            list.addView(if (driver == null) choice else withInfo(env, choice, driver))
        }
        if (env.isGame) addChoice(null, "Use global driver", controller.nameOf(env.settings.gpuDriverId))
        addChoice(LauncherSettings.SYSTEM_DRIVER, "System driver", "The Vulkan driver that came with this device.")
        controller.list().forEach { addChoice(it.id, it.label, it.author.ifBlank { it.description }, it) }
        addView(
            OptionRow.option(
                activity, "GPU driver",
                "A custom driver such as Turnip can fix graphics bugs. If one stops the game from starting twice in a row, the launcher switches back to the system driver. Tap Info on a driver for details, to set it for all games or this game, or to delete it.",
                list,
            ),
        )
        addView(OptionRow.sectionHeader(activity, "Get drivers"))
        addView(actions(env))
        addView(
            OptionRow.note(activity, "Imported drivers are checked first: arm64 library, 16 KiB page alignment and an Android (not desktop Linux or Windows) build.").apply {
                setPadding(0, activity.dp(Theme.SPACE_M), 0, 0)
            },
        )
    }

    private fun withInfo(env: TabEnv, choice: View, driver: GpuDriver): View {
        val activity = env.activity
        val info = Buttons.secondary(activity, "Info") { showInfo(env, driver) }
        return LinearLayout(activity).apply {
            orientation = LinearLayout.HORIZONTAL
            gravity = Gravity.CENTER_VERTICAL
            addView(choice, LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1f))
            addView(info, LinearLayout.LayoutParams(LinearLayout.LayoutParams.WRAP_CONTENT, LinearLayout.LayoutParams.WRAP_CONTENT).apply {
                marginStart = activity.dp(Theme.SPACE_S)
                topMargin = activity.dp(Theme.SPACE_S)
            })
        }
    }

    private fun showInfo(env: TabEnv, driver: GpuDriver) {
        DriverInfoDialog.show(
            env.activity, driver,
            DriverActions(
                useGlobally = { useGlobally(env, driver) },
                useForGame = if (env.isGame) ({ env.edit { it.copy(driverId = driver.id) }; env.rebuild() }) else null,
                delete = { delete(env, driver) },
            ),
        )
    }

    /** Global scope edits the staged choice; from a game's settings the global default is written at once. */
    private fun useGlobally(env: TabEnv, driver: GpuDriver) {
        if (env.isGame) env.settings.gpuDriverId = driver.id else env.edit { it.copy(driverId = driver.id) }
        env.rebuild()
    }

    private fun delete(env: TabEnv, driver: GpuDriver) {
        env.host.drivers.remove(driver)
        if (env.draft.driverId == driver.id) {
            env.edit { it.copy(driverId = if (env.isGame) null else LauncherSettings.SYSTEM_DRIVER) }
        }
        env.rebuild()
    }

    private fun actions(env: TabEnv): View {
        val activity = env.activity
        val controller = env.host.drivers
        val buttons = listOf(
            Buttons.secondary(activity, "Download drivers") {
                controller.openBrowser(env.isGame) { driver, target ->
                    when (target) {
                        DriverTarget.GLOBAL -> useGlobally(env, driver)
                        DriverTarget.THIS_GAME -> env.edit { it.copy(driverId = driver.id) }
                        DriverTarget.INSTALL_ONLY -> Unit
                    }
                    env.rebuild()
                }
            },
            Buttons.secondary(activity, "Import driver (.zip)") {
                controller.openPicker { driver ->
                    env.edit { it.copy(driverId = driver.id) }
                    env.rebuild()
                }
            },
        )
        val horizontal = activity.isWide()
        return LinearLayout(activity).apply {
            orientation = if (horizontal) LinearLayout.HORIZONTAL else LinearLayout.VERTICAL
            buttons.forEach { addView(it, spacedParams(activity, horizontal)) }
        }
    }

    private fun spacedParams(context: Context, horizontal: Boolean) =
        LinearLayout.LayoutParams(
            if (horizontal) LinearLayout.LayoutParams.WRAP_CONTENT else LinearLayout.LayoutParams.MATCH_PARENT,
            LinearLayout.LayoutParams.WRAP_CONTENT,
        ).apply {
            topMargin = context.dp(Theme.SPACE_S)
            if (horizontal) marginEnd = context.dp(Theme.SPACE_S)
        }
}
