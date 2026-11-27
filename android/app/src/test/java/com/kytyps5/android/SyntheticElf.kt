package com.kytyps5.android

import java.nio.ByteBuffer
import java.nio.ByteOrder

/**
 * Builds tiny ELF64 images for driver-validation tests: header, program headers, and (optionally)
 * a dynamic section with DT_NEEDED entries. Layout: [ehdr 64][phdrs][dynamic][dynstr], one PT_LOAD
 * covering the whole file at vaddr 0, so file offsets equal virtual addresses.
 */
object SyntheticElf {
    private const val EHDR = 64
    private const val PHDR = 56

    fun build(
        elfClass: Int = 2,
        data: Int = 1,
        type: Int = 3,
        machine: Int = 183,
        loadAlign: Long = 0x4000,
        loadSegments: Int = 1,
        needed: List<String> = listOf("libc.so", "libdl.so"),
    ): ByteArray {
        val strtab = ("\u0000" + needed.joinToString("\u0000") + "\u0000").toByteArray()
        val phnum = loadSegments + 1
        val dynOffset = EHDR + PHDR * phnum
        val dynSize = (needed.size + 2) * 16
        val strOffset = dynOffset + dynSize
        val total = strOffset + strtab.size
        val buf = ByteBuffer.allocate(total).order(ByteOrder.LITTLE_ENDIAN)
        buf.put(byteArrayOf(0x7F, 'E'.code.toByte(), 'L'.code.toByte(), 'F'.code.toByte(), elfClass.toByte(), data.toByte(), 1))
        buf.position(16)
        buf.putShort(type.toShort()).putShort(machine.toShort()).putInt(1)
        buf.putLong(0).putLong(EHDR.toLong()).putLong(0)
        buf.putInt(0).putShort(EHDR.toShort()).putShort(PHDR.toShort()).putShort(phnum.toShort()).putShort(0).putShort(0).putShort(0)
        repeat(loadSegments) { phdr(buf, type = 1, offset = 0, filesz = total.toLong(), align = loadAlign) }
        phdr(buf, type = 2, offset = dynOffset.toLong(), filesz = dynSize.toLong(), align = 8)
        var nameAt = 1L
        needed.forEach { name ->
            buf.putLong(1).putLong(nameAt)
            nameAt += name.length + 1
        }
        buf.putLong(5).putLong(strOffset.toLong())
        buf.putLong(0).putLong(0)
        buf.put(strtab)
        return buf.array()
    }

    private fun phdr(buf: ByteBuffer, type: Int, offset: Long, filesz: Long, align: Long) {
        buf.putInt(type).putInt(5).putLong(offset).putLong(offset).putLong(offset)
        buf.putLong(filesz).putLong(filesz).putLong(align)
    }
}
