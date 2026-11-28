package com.kytyps5.android.settings

import android.view.View
import android.widget.LinearLayout
import com.kytyps5.android.ui.OptionRow

/** Version and emulator library status. */
object AboutTab {
    fun build(env: TabEnv): View = LinearLayout(env.activity).apply {
        orientation = LinearLayout.VERTICAL
        val activity = env.activity
        addView(OptionRow.option(activity, activity.getString(com.kytyps5.android.R.string.app_name), "Version ${env.host.versionName()}.", OptionRow.note(activity, "Licensed under GPL-2.0-only.")))
        addView(OptionRow.option(activity, "Emulator library", "The native emulator the launcher starts for each game.", OptionRow.note(activity, env.host.nativeLibraryStatus())))
    }
}
