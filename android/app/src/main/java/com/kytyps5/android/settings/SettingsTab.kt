package com.kytyps5.android.settings

import android.view.View

/** Tabs of the settings screen; [forScope] lists the ones that apply (game scope swaps Storage and About for Game). */
enum class SettingsTab(val title: String, val build: (TabEnv) -> View) {
    GRAPHICS("Graphics", GraphicsTab::build),
    DRIVERS("GPU driver", DriversTab::build),
    CONTROLS("Controls & HUD", ControlsTab::build),
    GAME("Presets & variables", GameTab::build),
    STORAGE("Storage & diagnostics", StorageTab::build),
    ABOUT("About", AboutTab::build);

    companion object {
        fun forScope(scope: SettingsScope): List<SettingsTab> = when (scope) {
            SettingsScope.Global -> listOf(GRAPHICS, DRIVERS, CONTROLS, STORAGE, ABOUT)
            is SettingsScope.Game -> listOf(GRAPHICS, DRIVERS, CONTROLS, GAME)
        }
    }
}
