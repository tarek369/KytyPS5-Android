package com.kytyps5.android.settings

import android.view.View
import android.widget.LinearLayout
import com.kytyps5.android.settings.options.OptionTab
import com.kytyps5.android.ui.OptionRow

/** Console language, network, storage permission, debug switches and log export. */
object SystemTab {
    fun build(env: TabEnv): View = LinearLayout(env.activity).apply {
        orientation = LinearLayout.VERTICAL
        addView(OptionControls.tab(env, OptionTab.SYSTEM))
        addView(OptionRow.sectionHeader(env.activity, "Storage and diagnostics"))
        addView(StorageTab.build(env))
    }
}
