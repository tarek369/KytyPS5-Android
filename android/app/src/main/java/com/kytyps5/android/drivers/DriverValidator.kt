package com.kytyps5.android.drivers

import com.kytyps5.android.GpuDriverMeta
import com.kytyps5.android.stringOr
import java.nio.ByteBuffer
import org.json.JSONException
import org.json.JSONObject

/** Result of checking a driver package before it is accepted; [Rejected.message] is shown to the user. */
sealed interface DriverValidation {
    data class Valid(val meta: GpuDriverMeta) : DriverValidation
    data class Rejected(val message: String) : DriverValidation
}

/**
 * Validates an unpacked AdrenoTools driver package: meta.json, the named library and its ELF
 * header. Pure (no Android or file access): the library bytes arrive through [readLibrary], and the
 * device's API level through [deviceSdk], so every rule is unit-testable.
 */
class DriverValidator(
    private val deviceSdk: Int,
    // Only devices with 16 KiB pages (some Android 15+ builds) need 16 KiB-aligned drivers; most
    // current devices use 4 KiB pages and load 4 KiB-aligned Turnip builds fine.
    private val devicePageSize: Long = ElfInspector.MIN_PAGE_ALIGN,
) {

    fun validate(metaJson: String?, entryNames: Set<String>, readLibrary: (String) -> ByteBuffer?): DriverValidation {
        if (metaJson == null) return reject("Not a driver package: there is no ${GpuDriverMeta.FILE_NAME} in the zip.")
        val raw = try {
            JSONObject(metaJson)
        } catch (e: JSONException) {
            return reject("${GpuDriverMeta.FILE_NAME} is not valid JSON (${e.message?.substringBefore(" at ")}).")
        }
        val libraryName = raw.stringOr("libraryName")
        if (isWindowsName(libraryName) || entryNames.any(::isWindowsName)) return reject(WINDOWS_MESSAGE)
        val meta = GpuDriverMeta.parse(metaJson)
            ?: return reject("${GpuDriverMeta.FILE_NAME} must name the driver library in \"libraryName\" as a plain .so file name.")
        if (meta.minApi > deviceSdk) {
            return reject("This driver needs Android API ${meta.minApi} or newer; this device runs API $deviceSdk.")
        }
        val library = readLibrary(meta.libraryName)
            ?: return reject("The zip does not contain ${meta.libraryName}, the library named in ${GpuDriverMeta.FILE_NAME}.")
        if (library.remaining() > MAX_LIBRARY_BYTES) {
            return reject("${meta.libraryName} is ${library.remaining() shr 20} MiB; a driver library larger than ${MAX_LIBRARY_BYTES shr 20} MiB is not accepted.")
        }
        val report = ElfInspector.inspect(library, devicePageSize)
        return report.problems.firstOrNull()?.let { reject(messageFor(it, meta.libraryName, report)) }
            ?: DriverValidation.Valid(meta)
    }

    private fun messageFor(problem: ElfReport.Problem, library: String, report: ElfReport): String = when (problem) {
        ElfReport.Problem.WINDOWS_PE -> WINDOWS_MESSAGE
        ElfReport.Problem.NOT_ELF -> "$library is not a Linux shared library (no ELF header)."
        ElfReport.Problem.NOT_ELF64_LE -> "$library is not a 64-bit little-endian ELF library. Android needs an arm64 build."
        ElfReport.Problem.NOT_SHARED_OBJECT -> "$library is an ELF file but not a shared object (.so); it cannot be loaded as a driver."
        ElfReport.Problem.NOT_AARCH64 -> "$library was not built for arm64 (AArch64). This app only runs arm64 drivers."
        ElfReport.Problem.TRUNCATED -> "$library is truncated or corrupt; download the package again."
        ElfReport.Problem.NO_LOAD_SEGMENT -> "$library has no loadable segments, so it cannot be a working driver."
        ElfReport.Problem.PAGE_ALIGNMENT ->
            "$library is not aligned for 16 KiB pages, which this device uses. Use a driver linked with max-page-size=16384."
        ElfReport.Problem.DESKTOP_GLIBC -> {
            val loader = report.neededLibraries.firstOrNull { it == "libc.so.6" || it.startsWith("ld-") } ?: "libc.so.6"
            "$library is a desktop Linux (glibc) driver: it depends on $loader, which Android does not have. Use an Android (bionic) build."
        }
    }

    private fun isWindowsName(name: String): Boolean = name.lowercase().endsWith(".dll")

    private fun reject(message: String) = DriverValidation.Rejected(message)

    companion object {
        const val MAX_LIBRARY_BYTES = 128L shl 20
        private const val WINDOWS_MESSAGE = "This is a Windows driver (DLL / PE file). Android needs an arm64 Linux .so library."
    }
}
