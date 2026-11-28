package com.kytyps5.android.settings

import android.app.Activity
import android.view.View
import android.widget.LinearLayout
import com.kytyps5.android.ui.Buttons
import com.kytyps5.android.ui.Card
import com.kytyps5.android.ui.OptionRow
import com.kytyps5.android.ui.Text
import com.kytyps5.android.ui.Theme
import com.kytyps5.android.ui.dp
import com.kytyps5.android.ui.isWide

/** Game folders: the main folder, extra folders and the app's own folder, as in CapyPS5's "Game folders". */
object FoldersTab {
    fun build(env: TabEnv): View = LinearLayout(env.activity).apply {
        orientation = LinearLayout.VERTICAL
        val activity = env.activity
        val host = env.host
        addView(
            OptionRow.option(
                activity, "Main folder", "Where KytyPS5 looks for game dumps (up to three folders deep).",
                folderRow(activity, host.gamesRoot(), null),
            ),
        )
        addView(OptionRow.sectionHeader(activity, "More folders"))
        val extras = host.extraGameFolders()
        if (extras.isEmpty()) addView(OptionRow.note(activity, "No extra folders. Add one for an SD card or a second library."))
        extras.forEach { path -> addView(folderRow(activity, path) { host.removeGameFolder(path); env.rebuild() }) }
        addView(OptionRow.sectionHeader(activity, "App folder"))
        addView(
            OptionRow.option(
                activity, "Scanned automatically", "Games copied here need no folder permission.",
                Text.mono(activity, host.appGamesFolder(), Theme.TEXT),
            ),
        )
        addView(buttons(env))
        addView(OptionRow.note(activity, if (host.hasAllFilesAccess()) "All-files access granted." else "All-files access is not granted; folders on shared storage cannot be read until it is."))
    }

    private fun folderRow(activity: Activity, path: String, onRemove: (() -> Unit)?): View =
        LinearLayout(activity).apply {
            orientation = LinearLayout.HORIZONTAL
            gravity = android.view.Gravity.CENTER_VERTICAL
            addView(Text.mono(activity, path, Theme.TEXT), LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1f))
            if (onRemove != null) addView(Buttons.danger(activity, "Remove") { onRemove() })
            setPadding(0, activity.dp(Theme.SPACE_S), 0, activity.dp(Theme.SPACE_S))
        }

    private fun buttons(env: TabEnv): View {
        val activity = env.activity
        val horizontal = activity.isWide()
        val items = listOf(
            Buttons.secondary(activity, "Choose main folder") { env.host.chooseGamesFolder() },
            Buttons.secondary(activity, "Add folder") { env.host.addGameFolder() },
            Buttons.secondary(activity, "Rescan") { env.host.rescanGames() },
        )
        return LinearLayout(activity).apply {
            orientation = if (horizontal) LinearLayout.HORIZONTAL else LinearLayout.VERTICAL
            setPadding(0, activity.dp(Theme.SPACE_M), 0, activity.dp(Theme.SPACE_S))
            items.forEach {
                addView(it, LinearLayout.LayoutParams(
                    if (horizontal) LinearLayout.LayoutParams.WRAP_CONTENT else LinearLayout.LayoutParams.MATCH_PARENT,
                    LinearLayout.LayoutParams.WRAP_CONTENT,
                ).apply {
                    if (horizontal) marginEnd = activity.dp(Theme.SPACE_S) else bottomMargin = activity.dp(Theme.SPACE_S)
                })
            }
        }
    }
}
