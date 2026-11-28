package com.kytyps5.android.settings.options

import java.util.Locale

/**
 * The console language id (--console-language) closest to a device locale.
 * Adapted from CapyPS5 (github.com/Ghael-V/CapyPS5, GPL-2.0) deviceConsoleLanguage.
 */
object DeviceLanguage {
    private val BRITISH = setOf("GB", "IE", "AU", "NZ", "ZA", "IN")
    private val TRADITIONAL = setOf("TW", "HK", "MO")

    fun consoleId(locale: Locale): Int {
        val country = locale.country
        return when (locale.language) {
            "ja" -> 0
            "en" -> if (country in BRITISH) 18 else 1
            "fr" -> if (country == "CA") 22 else 2
            "es" -> if (country == "ES" || country.isEmpty()) 3 else 20
            "de" -> 4
            "it" -> 5
            "nl" -> 6
            "pt" -> if (country == "BR") 17 else 7
            "ru" -> 8
            "ko" -> 9
            "zh" -> if (locale.script == "Hant" || country in TRADITIONAL) 10 else 11
            "fi" -> 12
            "sv" -> 13
            "da" -> 14
            "nb", "nn", "no" -> 15
            "pl" -> 16
            "tr" -> 19
            "ar" -> 21
            "cs" -> 23
            "hu" -> 24
            "el" -> 25
            "ro" -> 26
            "th" -> 27
            "vi" -> 28
            "id", "in" -> 29
            "uk" -> 30
            else -> LaunchContext.DEFAULT_LANGUAGE
        }
    }
}
