package com.kytyps5.android.library

import com.kytyps5.android.GameEntry
import com.kytyps5.android.ScanResult
import java.io.File

/** The folders the library scans (main folder, extra folders, the app's own folder) and how their results combine. */
object GameRoots {
    /** Distinct roots in scan order; blank entries are dropped. */
    fun all(primary: String, extras: List<String>, appFolder: String?): List<File> =
        (listOf(primary) + extras + listOfNotNull(appFolder))
            .filter { it.isNotBlank() }
            .distinct()
            .map(::File)

    /**
     * One result for several scans: games from every root that worked, deduplicated by path. Only when
     * no root found anything is a failure reported, naming the first failing root; the app folder (last)
     * not existing yet is not an error as long as another root worked.
     */
    fun merge(results: List<ScanResult>): ScanResult {
        val games: List<GameEntry> = results.filterIsInstance<ScanResult.Found>().flatMap { it.games }
        if (games.isNotEmpty()) return ScanResult.Found(games.distinctBy { it.path }.sortedBy { it.title.lowercase() })
        results.firstOrNull { it is ScanResult.Found }?.let { return it }
        return results.filterIsInstance<ScanResult.Failure>().firstOrNull() ?: ScanResult.Found(emptyList())
    }
}
