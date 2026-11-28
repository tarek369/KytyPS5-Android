package com.kytyps5.android.library

import com.kytyps5.android.GameEntry
import com.kytyps5.android.ScanResult
import java.io.File
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test

class GameRootsTest {
    private fun game(path: String, title: String) = GameEntry(File(path), title)

    @Test
    fun rootsAreDistinctAndKeepScanOrder() {
        val roots = GameRoots.all("/a", listOf("/b", "/a", ""), "/app")
        assertEquals(listOf("/a", "/b", "/app"), roots.map { it.path })
    }

    @Test
    fun gamesFromEveryRootMergeWithoutDuplicates() {
        val merged = GameRoots.merge(
            listOf(
                ScanResult.Found(listOf(game("/a/z", "Zed"), game("/a/x", "Alpha"))),
                ScanResult.Failure("Folder not found: /app"),
                ScanResult.Found(listOf(game("/a/x", "Alpha"), game("/b/m", "Mid"))),
            ),
        ) as ScanResult.Found
        assertEquals(listOf("Alpha", "Mid", "Zed"), merged.games.map { it.title })
    }

    @Test
    fun failureOnlyWhenNothingScanned() {
        val failure = GameRoots.merge(listOf(ScanResult.Failure("first"), ScanResult.Failure("second")))
        assertEquals("first", (failure as ScanResult.Failure).message)
        assertTrue(GameRoots.merge(listOf(ScanResult.Failure("x"), ScanResult.Found(emptyList()))) is ScanResult.Found)
    }
}
