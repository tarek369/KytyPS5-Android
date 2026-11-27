package com.kytyps5.android.settings

import android.view.View
import android.widget.LinearLayout
import com.kytyps5.android.RenderScale
import com.kytyps5.android.Resolution

/** Resolution, internal render scale and GPU clock. */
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
                title = "Render scale",
                description = "Draws the game's big render targets at a fraction of their size. Lower is faster; the screen stays at the chosen resolution.",
                values = RenderScale.entries,
                label = { it.label },
                selected = env.draft.renderScale,
                global = env.settings.renderScale,
            ) { value -> env.edit { it.copy(renderScale = value) } },
        )
        addView(
            env.flag(
                title = "Max GPU clock",
                description = "Runs the GPU at its top speed for about 1.85x faster GPU work. The device gets hotter and the battery drains faster.",
                selected = env.draft.gpuTurbo,
                global = env.settings.gpuTurbo,
            ) { value -> env.edit { it.copy(gpuTurbo = value) } },
        )
    }
}
