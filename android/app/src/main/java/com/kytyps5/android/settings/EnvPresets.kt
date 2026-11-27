package com.kytyps5.android.settings

/** Common Turnip / Mesa variables offered as one-tap additions to a per-game variable list. */
object EnvPresets {
    val ALL: List<Pair<String, String>> = listOf(
        "TU_DEBUG=sysmem" to "Force sysmem rendering (fixes GMEM corruption and rainbow textures)",
        "TU_DEBUG=gmem" to "Force GMEM (tile) rendering",
        "TU_DEBUG=noubwc" to "Disable UBWC compression",
        "TU_DEBUG=nolrz" to "Disable low-resolution Z",
        "TU_DEBUG=startup" to "Log Turnip startup info to logcat",
        "MESA_VK_WSI_PRESENT_MODE=mailbox" to "Present without vsync waits",
        "MESA_SHADER_CACHE_DISABLE=true" to "Disable Mesa's on-disk shader cache",
    )
}
