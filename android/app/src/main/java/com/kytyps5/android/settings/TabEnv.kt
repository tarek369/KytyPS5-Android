package com.kytyps5.android.settings

import android.app.Activity
import android.view.View
import com.kytyps5.android.LauncherSettings
import com.kytyps5.android.ui.OptionRow
import com.kytyps5.android.ui.Segment
import com.kytyps5.android.ui.SegmentedControl

/**
 * Everything a settings tab needs to draw itself and report edits: the current [draft], the
 * [scope], the [host], [edit] to stage a change (the draft is replaced, never mutated) and
 * [rebuild] to redraw the tab after a change that affects what it shows.
 */
class TabEnv(
    val host: SettingsHost,
    val scope: SettingsScope,
    val settings: LauncherSettings,
    val draft: SettingsDraft,
    val edit: ((SettingsDraft) -> SettingsDraft) -> Unit,
    val rebuild: () -> Unit,
) {
    val activity: Activity get() = host.activity
    val isGame: Boolean get() = scope is SettingsScope.Game

    /** One-of-N option. In game scope a leading "Global (current)" segment maps to null. */
    fun <T : Any> choice(
        title: String,
        description: String,
        values: List<T>,
        label: (T) -> String,
        selected: T?,
        global: T,
        onChange: (T?) -> Unit,
    ): View {
        val segments = values.map { Segment<T?>(label(it), it) }
        val all = if (isGame) listOf(Segment<T?>("Global (${label(global)})", null)) + segments else segments
        val control = SegmentedControl(activity, all, selected, onChange)
        return OptionRow.option(activity, title, description, control)
    }

    /** On/off option. Game scope offers Global / On / Off; global scope a plain switch row. */
    fun flag(
        title: String,
        description: String,
        selected: Boolean?,
        global: Boolean,
        onChange: (Boolean?) -> Unit,
    ): View = if (isGame) {
        choice(title, description, listOf(true, false), { if (it) "On" else "Off" }, selected, global, onChange)
    } else {
        OptionRow.toggle(activity, title, description, selected ?: global) { onChange(it) }
    }
}
