package com.kytyps5.android.settings

import android.view.View
import com.kytyps5.android.R

/**
 * Tabs of the settings screen, in the order CapyPS5 (github.com/Ghael-V/CapyPS5, GPL-2.0) lists them:
 * Graphics, Post-processing, Performance, Controls, Game folders, System, About. A game's own
 * settings keep the four option tabs and add Presets & variables.
 */
enum class SettingsTab(val title: String, val icon: Int, val build: (TabEnv) -> View) {
    GRAPHICS("Graphics", R.drawable.ic_image, GraphicsTab::build),
    POSTFX("Post-processing", R.drawable.ic_sparkle, PostFxTab::build),
    PERFORMANCE("Performance", R.drawable.ic_speed, PerformanceTab::build),
    CONTROLS("Controls", R.drawable.ic_gamepad, ControlsTab::build),
    FOLDERS("Game folders", R.drawable.ic_folder, FoldersTab::build),
    SYSTEM("System", R.drawable.ic_settings, SystemTab::build),
    GAME("Presets & variables", R.drawable.ic_tune, GameTab::build),
    ABOUT("About", R.drawable.ic_info, AboutTab::build);

    companion object {
        fun forScope(scope: SettingsScope): List<SettingsTab> = when (scope) {
            SettingsScope.Global -> listOf(GRAPHICS, POSTFX, PERFORMANCE, CONTROLS, FOLDERS, SYSTEM, ABOUT)
            is SettingsScope.Game -> listOf(GRAPHICS, POSTFX, PERFORMANCE, CONTROLS, GAME)
        }
    }
}
