package com.kytyps5.android.diagnostics

import android.content.ContentProvider
import android.content.ContentValues
import android.database.Cursor
import android.database.MatrixCursor
import android.net.Uri
import android.os.ParcelFileDescriptor
import android.provider.OpenableColumns
import java.io.File
import java.io.FileNotFoundException

/**
 * Read-only provider for exported logs and crash bundles (plain file names in shared_logs). The platform has no FileProvider (that class is
 * AndroidX and this app has no AndroidX dependency), so this serves the snapshot written by
 * [LogExport.prepare] and nothing else.
 */
class LogShareProvider : ContentProvider() {
    private fun logFile(uri: Uri): File? {
        val dir = context?.filesDir ?: return null
        val name = uri.pathSegments.singleOrNull()?.takeIf { SAFE_NAME.matches(it) } ?: return null
        return File(File(dir, LogExport.SHARED_DIR), name).takeIf { it.isFile }
    }

    override fun onCreate(): Boolean = true

    override fun getType(uri: Uri): String =
        if (uri.lastPathSegment?.endsWith(".zip") == true) "application/zip" else "text/plain"

    override fun openFile(uri: Uri, mode: String): ParcelFileDescriptor {
        if (mode != "r") throw FileNotFoundException("read-only")
        val file = logFile(uri) ?: throw FileNotFoundException(uri.toString())
        return ParcelFileDescriptor.open(file, ParcelFileDescriptor.MODE_READ_ONLY)
    }

    override fun query(uri: Uri, projection: Array<String>?, selection: String?, args: Array<String>?, order: String?): Cursor? {
        val file = logFile(uri) ?: return null
        val columns = projection ?: arrayOf(OpenableColumns.DISPLAY_NAME, OpenableColumns.SIZE)
        val row = columns.map { if (it == OpenableColumns.SIZE) file.length() else file.name }
        return MatrixCursor(columns).apply { addRow(row) }
    }

    private companion object {
        val SAFE_NAME = Regex("[A-Za-z0-9._-]{1,80}")
    }

    override fun insert(uri: Uri, values: ContentValues?): Uri? = null
    override fun delete(uri: Uri, selection: String?, args: Array<String>?): Int = 0
    override fun update(uri: Uri, values: ContentValues?, selection: String?, args: Array<String>?): Int = 0
}
