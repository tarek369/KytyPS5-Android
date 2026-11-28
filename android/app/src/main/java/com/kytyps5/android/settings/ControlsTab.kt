package com.kytyps5.android.settings

import android.view.View
import android.widget.LinearLayout
import com.kytyps5.android.ui.Buttons
import com.kytyps5.android.settings.options.OptionTab
import com.kytyps5.android.ui.OptionRow
import com.kytyps5.android.ui.Segment
import com.kytyps5.android.ui.SegmentedControl

/** On-screen controller and the performance HUD. */
object ControlsTab {
    fun build(env: TabEnv): View = LinearLayout(env.activity).apply {
        orientation = LinearLayout.VERTICAL
        addView(
            env.flag(
                title = "Touch controls",
                description = "Shows an on-screen controller during the game. It hides itself while a gamepad is connected.",
                selected = env.draft.touchControls,
                global = env.settings.touchControlsEnabled,
            ) { value -> env.edit { it.copy(touchControls = value) } },
        )
        addView(
            env.flag(
                title = "Performance HUD",
                description = "Shows FPS, frame time, GPU load, temperatures, memory and battery over the game.",
                selected = env.draft.hud,
                global = env.settings.hudEnabled,
            ) { value -> env.edit { it.copy(hud = value) } },
        )
        if (!env.isGame) addView(opacityOption(env))
        addView(OptionControls.tab(env, OptionTab.CONTROLS))
        addView(layoutOption(env))
    }

    private fun opacityOption(env: TabEnv): View = OptionRow.option(
        env.activity, "Touch controls opacity", "How solid the on-screen buttons look. Can also be changed from the in-game menu.",
        SegmentedControl(env.activity, OPACITIES.map { Segment("$it%", it) }, nearest(env.draft.controlsOpacity)) { value ->
            env.edit { it.copy(controlsOpacity = value) }
        },
    )

    private fun nearest(value: Int): Int = OPACITIES.minByOrNull { kotlin.math.abs(it - value) } ?: OPACITIES.first()

    private fun layoutOption(env: TabEnv): View {
        val activity = env.activity
        val game = (env.scope as? SettingsScope.Game)?.game
        if (game == null) {
            return OptionRow.option(
                activity, "Controller layout",
                "Move and resize the buttons from the in-game menu (swipe from the left edge, Back, or Select + Start) under Edit controls.",
                OptionRow.note(activity, "Each game can keep its own layout."),
            )
        }
        val reset = Buttons.secondary(activity, "Reset this game's layout") {
            env.host.layouts.deleteGameLayout(game.path)
            env.rebuild()
        }.apply { isEnabled = env.host.layouts.hasGameLayout(game.path); alpha = if (isEnabled) 1f else DISABLED_ALPHA }
        return OptionRow.option(
            activity, "Controller layout",
            "Goes back to the shared layout for this game. Edit layouts from the in-game menu under Edit controls.",
            reset,
        )
    }

    private val OPACITIES = listOf(100, 75, 50, 25)
    private const val DISABLED_ALPHA = 0.4f
}
