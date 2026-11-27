package com.kytyps5.android.drivers

import java.nio.ByteBuffer
import java.nio.ByteOrder

/** What [ElfInspector] found in a shared library; each [Problem] maps to one user-facing message. */
data class ElfReport(val problems: List<Problem>, val neededLibraries: List<String>) {
    val isClean: Boolean get() = problems.isEmpty()

    enum class Problem {
        NOT_ELF,
        WINDOWS_PE,
        NOT_ELF64_LE,
        NOT_SHARED_OBJECT,
        NOT_AARCH64,
        TRUNCATED,
        NO_LOAD_SEGMENT,
        PAGE_ALIGNMENT,
        DESKTOP_GLIBC,
    }
}

/**
 * Pure-Kotlin ELF64 header reader over a [ByteBuffer]: just enough to tell an Android arm64 Vulkan
 * driver from a desktop Linux build, a 4 KiB-aligned one, or a Windows DLL. Never throws on bad
 * input; out-of-range reads are reported as [ElfReport.Problem.TRUNCATED].
 */
object ElfInspector {
    const val EM_AARCH64 = 183
    const val ET_DYN = 3
    const val PT_LOAD = 1
    const val PT_DYNAMIC = 2
    const val DT_NEEDED = 1L
    const val DT_STRTAB = 5L
    const val MIN_PAGE_ALIGN = 0x4000L

    private const val ELF_HEADER_SIZE = 64
    private const val PHDR_SIZE = 56
    private const val DYN_SIZE = 16
    private const val MAX_PHDRS = 256
    private const val MAX_DYN_ENTRIES = 4096
    private const val MAX_NAME_LENGTH = 256
    private const val CLASS_64 = 2
    private const val DATA_LSB = 1
    private val DESKTOP_LOADERS = listOf("libc.so.6", "libm.so.6", "libpthread.so.0", "libdl.so.2")

    private class Truncated : Exception()

    private data class Segment(val type: Int, val offset: Long, val vaddr: Long, val fileSize: Long, val align: Long)

    /** [pageSize]: the device's memory page size; a PT_LOAD aligned below it cannot be mapped. */
    fun inspect(source: ByteBuffer, pageSize: Long = MIN_PAGE_ALIGN): ElfReport {
        val buf = source.duplicate().order(ByteOrder.LITTLE_ENDIAN)
        header(buf)?.let { return ElfReport(listOf(it), emptyList()) }
        return try {
            readElf(buf, pageSize)
        } catch (e: Truncated) {
            ElfReport(listOf(ElfReport.Problem.TRUNCATED), emptyList())
        }
    }

    /** First blocking problem of the identification bytes, or null when this is ELF64 little-endian. */
    private fun header(buf: ByteBuffer): ElfReport.Problem? {
        if (buf.limit() >= 2 && buf.get(0) == 'M'.code.toByte() && buf.get(1) == 'Z'.code.toByte()) {
            return ElfReport.Problem.WINDOWS_PE
        }
        val magic = buf.limit() >= 4 && buf.get(0) == 0x7F.toByte() && buf.get(1) == 'E'.code.toByte() &&
            buf.get(2) == 'L'.code.toByte() && buf.get(3) == 'F'.code.toByte()
        return when {
            !magic -> ElfReport.Problem.NOT_ELF
            buf.limit() < ELF_HEADER_SIZE -> ElfReport.Problem.TRUNCATED
            buf.get(4).toInt() != CLASS_64 || buf.get(5).toInt() != DATA_LSB -> ElfReport.Problem.NOT_ELF64_LE
            else -> null
        }
    }

    private fun readElf(buf: ByteBuffer, pageSize: Long): ElfReport {
        val problems = linkedSetOf<ElfReport.Problem>()
        if (u16(buf, 16) != ET_DYN) problems += ElfReport.Problem.NOT_SHARED_OBJECT
        if (u16(buf, 18) != EM_AARCH64) problems += ElfReport.Problem.NOT_AARCH64
        val segments = segments(buf)
        val loads = segments.filter { it.type == PT_LOAD }
        if (loads.isEmpty()) problems += ElfReport.Problem.NO_LOAD_SEGMENT
        if (loads.any { it.align < pageSize }) problems += ElfReport.Problem.PAGE_ALIGNMENT
        val needed = neededLibraries(buf, segments)
        if (needed.any(::isDesktopLoader)) problems += ElfReport.Problem.DESKTOP_GLIBC
        return ElfReport(problems.toList(), needed)
    }

    private fun segments(buf: ByteBuffer): List<Segment> {
        val offset = u64(buf, 32)
        val entrySize = u16(buf, 54)
        val count = u16(buf, 56)
        if (count > MAX_PHDRS || (count > 0 && entrySize < PHDR_SIZE)) throw Truncated()
        return (0 until count).map { i ->
            val at = offset + i.toLong() * entrySize
            Segment(
                type = u32(buf, at).toInt(),
                offset = u64(buf, at + 8),
                vaddr = u64(buf, at + 16),
                fileSize = u64(buf, at + 32),
                align = u64(buf, at + 48),
            )
        }
    }

    /** DT_NEEDED names; a malformed dynamic section yields none rather than rejecting the file. */
    private fun neededLibraries(buf: ByteBuffer, segments: List<Segment>): List<String> = try {
        val dynamic = segments.firstOrNull { it.type == PT_DYNAMIC }
        if (dynamic == null) emptyList() else readNeeded(buf, dynamic, segments)
    } catch (e: Truncated) {
        emptyList()
    }

    private fun readNeeded(buf: ByteBuffer, dynamic: Segment, segments: List<Segment>): List<String> {
        val names = mutableListOf<Long>()
        var strtab: Long? = null
        for (i in 0 until minOf(dynamic.fileSize / DYN_SIZE, MAX_DYN_ENTRIES.toLong())) {
            val at = dynamic.offset + i * DYN_SIZE
            val tag = u64(buf, at)
            val value = u64(buf, at + 8)
            if (tag == 0L) break
            if (tag == DT_NEEDED) names += value
            if (tag == DT_STRTAB) strtab = value
        }
        val table = strtab?.let { fileOffset(it, segments) } ?: return emptyList()
        return names.map { cString(buf, table + it) }
    }

    private fun fileOffset(vaddr: Long, segments: List<Segment>): Long? =
        segments.firstOrNull { it.type == PT_LOAD && vaddr >= it.vaddr && vaddr - it.vaddr < it.fileSize }
            ?.let { vaddr - it.vaddr + it.offset }

    private fun isDesktopLoader(name: String): Boolean =
        name in DESKTOP_LOADERS || name.startsWith("ld-linux") || name.startsWith("ld-musl")

    private fun cString(buf: ByteBuffer, at: Long): String {
        val out = StringBuilder()
        var pos = at
        while (out.length < MAX_NAME_LENGTH) {
            val b = byteAt(buf, pos++)
            if (b == 0.toByte()) break
            out.append(b.toInt().toChar())
        }
        return out.toString()
    }

    private fun byteAt(buf: ByteBuffer, at: Long): Byte {
        if (at < 0 || at >= buf.limit()) throw Truncated()
        return buf.get(at.toInt())
    }

    private fun u16(buf: ByteBuffer, at: Long): Int = checked(buf, at, 2) { buf.getShort(at.toInt()).toInt() and 0xFFFF }
    private fun u16(buf: ByteBuffer, at: Int): Int = u16(buf, at.toLong())
    private fun u32(buf: ByteBuffer, at: Long): Long = checked(buf, at, 4) { buf.getInt(at.toInt()).toLong() and 0xFFFFFFFFL }
    private fun u64(buf: ByteBuffer, at: Long): Long = checked(buf, at, 8) { buf.getLong(at.toInt()) }
    private fun u64(buf: ByteBuffer, at: Int): Long = u64(buf, at.toLong())

    private inline fun <T> checked(buf: ByteBuffer, at: Long, size: Int, read: () -> T): T {
        if (at < 0 || at + size > buf.limit()) throw Truncated()
        return read()
    }
}
