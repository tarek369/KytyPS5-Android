package com.kytyps5.android.settings

import android.view.View
import android.widget.LinearLayout
import com.kytyps5.android.RenderScale
import com.kytyps5.android.Resolution
import com.kytyps5.android.settings.options.OptionTab
import com.kytyps5.android.ui.OptionRow

/** Resolution, internal render scale, upscaling, sharpening, anti-aliasing and the GPU driver. */
object GraphicsTab {
    fun build(env: TabEnv): View = LinearLayout(env.activity).apply {
        orientation = LinearLayout.VERTICAL
        addView(
            env.choice(
                title = "Resolution",
                description = "Size of the picture sent to the screen. 1080p is sharper but needs a faster GPU.",
                values = Resolution.entries,
                label = { it.label },
                selected = env.draft.resolution,
                global = env.settings.resolution,
            ) { value -> env.edit { it.copy(resolution = value) } },
        )
        addView(
            env.choice(
                title = "Internal resolution",
                description = "Draws the game's big render targets at a fraction of their size. Lower is faster; the screen stays at the chosen resolution.",
                values = RenderScale.entries,
                label = { it.label },
                selected = env.draft.renderScale,
                global = env.settings.renderScale,
            ) { value -> env.edit { it.copy(renderScale = value) } },
        )
        addView(OptionControls.tab(env, OptionTab.GRAPHICS))
        addView(OptionRow.sectionHeader(env.activity, "GPU driver"))
        addView(DriversTab.build(env))
    }
}
