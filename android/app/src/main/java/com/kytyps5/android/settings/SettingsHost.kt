package com.kytyps5.android.settings

import android.app.Activity
import com.kytyps5.android.GpuDriverController
import com.kytyps5.android.input.OverlayProfileStore
import com.kytyps5.android.presets.GamePresets

/** What the settings tabs need from the launcher: services plus the few actions that leave the screen. */
interface SettingsHost {
    val activity: Activity
    val drivers: GpuDriverController
    val presets: GamePresets
    val layouts: OverlayProfileStore

    fun gamesRoot(): String
    fun hasAllFilesAccess(): Boolean
    fun chooseGamesFolder()
    /** Extra folders scanned besides [gamesRoot]. */
    fun extraGameFolders(): List<String>
    /** Opens the folder picker and adds the pick to the extra folders. */
    fun addGameFolder()
    fun removeGameFolder(path: String)
    /** The app's own games folder (always scanned), created on demand. */
    fun appGamesFolder(): String
    fun rescanGames()
    fun grantAllFilesAccess()
    fun exportLog()
    fun nativeLibraryStatus(): String
    fun versionName(): String
    fun debugSwitches(): String
    fun saveDebugSwitches(text: String)
}
