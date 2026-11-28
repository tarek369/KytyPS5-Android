package com.kytyps5.android.presets

/** Pure rules for which presets of a title are on and which GPU driver they prefer. */
object PresetSelection {
    /**
     * Ids that are on: the user's [saved] choice when there is one (even an empty one), else every
     * default-on preset of [available].
     */
    fun enabledIds(available: List<GamePreset>, saved: Set<String>?): Set<String> =
        saved ?: available.filter { it.defaultOn }.map { it.id }.toSet()

    /** Driver id named by the first enabled preset (catalog order) that names one, or null. */
    fun preferredDriver(available: List<GamePreset>, enabled: Set<String>): String? =
        available.firstOrNull { it.id in enabled && it.launch.preferredGpuDriver != null }?.launch?.preferredGpuDriver
}
