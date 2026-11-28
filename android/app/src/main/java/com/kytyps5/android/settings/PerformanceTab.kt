package com.kytyps5.android.settings

import android.view.View
import android.widget.LinearLayout
import com.kytyps5.android.settings.options.OptionTab

/** GPU clock, shader compilation, frame pacing and frame generation. */
object PerformanceTab {
    fun build(env: TabEnv): View = LinearLayout(env.activity).apply {
        orientation = LinearLayout.VERTICAL
        addView(
            env.flag(
                title = "Max GPU clock",
                description = "Runs the GPU at its top speed for about 1.85x faster GPU work. The device gets hotter and the battery drains faster.",
                selected = env.draft.gpuTurbo,
                global = env.settings.gpuTurbo,
            ) { value -> env.edit { it.copy(gpuTurbo = value) } },
        )
        addView(OptionControls.tab(env, OptionTab.PERFORMANCE))
    }
}
