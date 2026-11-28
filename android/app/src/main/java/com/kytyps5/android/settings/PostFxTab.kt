package com.kytyps5.android.settings

import android.view.View
import android.widget.LinearLayout
import com.kytyps5.android.ui.OptionRow

/** Post-processing effect chain (experimental: needs the renderer's KYTY_POSTFX support). */
object PostFxTab {
    fun build(env: TabEnv): View = LinearLayout(env.activity).apply {
        orientation = LinearLayout.VERTICAL
        addView(
            OptionRow.note(
                env.activity,
                "Full-screen effects applied after the game is drawn, in the order listed. Experimental: they take effect once the emulator build supports them.",
            ),
        )
        addView(OptionControls.postFx(env))
    }
}
