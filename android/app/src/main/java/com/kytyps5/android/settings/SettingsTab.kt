package com.kytyps5.android.settings

import android.view.View

/**
 * Tabs of the settings screen, in the order CapyPS5 (github.com/Ghael-V/CapyPS5, GPL-2.0) lists them:
 * Graphics, Post-processing, Performance, Controls, Game folders, System, About. A game's own
 * settings keep the four option tabs and add Presets & variables.
 */
enum class SettingsTab(val title: String, val build: (TabEnv) -> View) {
    GRAPHICS("Graphics", GraphicsTab::build),
    POSTFX("Post-processing", PostFxTab::build),
    PERFORMANCE("Performance", PerformanceTab::build),
    CONTROLS("Controls", ControlsTab::build),
    FOLDERS("Game folders", FoldersTab::build),
    SYSTEM("System", SystemTab::build),
    GAME("Presets & variables", GameTab::build),
    ABOUT("About", AboutTab::build);

    companion object {
        fun forScope(scope: SettingsScope): List<SettingsTab> = when (scope) {
            SettingsScope.Global -> listOf(GRAPHICS, POSTFX, PERFORMANCE, CONTROLS, FOLDERS, SYSTEM, ABOUT)
            is SettingsScope.Game -> listOf(GRAPHICS, POSTFX, PERFORMANCE, CONTROLS, GAME)
        }
    }
}
