package com.kytyps5.android

import android.app.Activity
import android.content.ActivityNotFoundException
import android.content.Intent
import android.net.Uri
import com.kytyps5.android.drivers.DriverBrowserDialog
import com.kytyps5.android.drivers.DriverTarget
import com.kytyps5.android.ui.ModalDialog
import java.io.IOException
import java.util.concurrent.ExecutorService

/**
 * Custom Vulkan driver services for the launcher: lists the imported drivers, imports a package
 * picked with the system file picker (validated by [GpuDriverStore]), opens the online browser and
 * removes drivers. The chosen driver's directory reaches the emulator as --gpu-driver (see
 * [LaunchArgs.forGame]). Screens decide which driver is selected; this class holds no UI.
 */
class GpuDriverController(
    private val activity: Activity,
    private val settings: LauncherSettings,
    private val worker: ExecutorService,
    private val post: (Runnable) -> Unit,
    private val showMessage: (String) -> Unit,
) {
    val store = GpuDriverStore(activity.filesDir)
    private var onImported: (GpuDriver) -> Unit = {}

    fun list(): List<GpuDriver> = store.list()

    /** The driver [gamePath] launches with (per-game override, else global), or null for the system driver. */
    fun driverFor(gamePath: String, presetPreferred: String? = null): GpuDriver? =
        GpuDriverChoice.resolve(
            settings.gpuDriverId,
            settings.gameGpuDriverOverride(gamePath),
            isImported = { store.find(it) != null },
            presetPreferred = presetPreferred,
        )?.let(store::find)

    fun driverDirFor(gamePath: String, presetPreferred: String? = null): String? =
        driverFor(gamePath, presetPreferred)?.directory?.absolutePath

    fun nameOf(id: String): String =
        if (id == LauncherSettings.SYSTEM_DRIVER) SYSTEM_LABEL else store.find(id)?.label ?: "$SYSTEM_LABEL (missing: $id)"

    /** Short description of the driver a game will use, for the library's game summary. */
    fun summaryFor(gamePath: String, presetPreferred: String? = null): String =
        driverFor(gamePath, presetPreferred)?.label ?: SYSTEM_LABEL

    fun remove(driver: GpuDriver) {
        if (store.delete(driver.id)) {
            if (settings.gpuDriverId == driver.id) settings.gpuDriverId = LauncherSettings.SYSTEM_DRIVER
            showMessage("Removed ${driver.label}.")
        } else {
            showMessage("Could not remove ${driver.label}.")
        }
    }

    /** Opens the system file picker; [imported] runs with the new driver once it passed validation. */
    fun openPicker(imported: (GpuDriver) -> Unit) {
        onImported = imported
        val intent = Intent(Intent.ACTION_OPEN_DOCUMENT).apply {
            addCategory(Intent.CATEGORY_OPENABLE)
            type = "*/*"
            putExtra(Intent.EXTRA_MIME_TYPES, arrayOf("application/zip", "application/x-zip-compressed", "application/octet-stream"))
        }
        try {
            activity.startActivityForResult(intent, REQUEST_PICK_DRIVER)
        } catch (e: ActivityNotFoundException) {
            showMessage("No file picker is available on this device.")
        }
    }

    /** Import a package picked with ACTION_OPEN_DOCUMENT; called from onActivityResult. */
    fun onPicked(uri: Uri) {
        showMessage("Checking and importing driver...")
        worker.execute {
            val result = try {
                activity.contentResolver.openInputStream(uri)?.use(store::import)
                    ?: DriverImportResult.Failure("Could not open the picked file.")
            } catch (e: IOException) {
                DriverImportResult.Failure("Could not open the picked file: ${e.message}")
            } catch (e: SecurityException) {
                DriverImportResult.Failure("No permission to read the picked file.")
            }
            post(Runnable { finishImport(result) })
        }
    }

    private fun finishImport(result: DriverImportResult) {
        when (result) {
            is DriverImportResult.Imported -> {
                showMessage("Imported ${result.driver.label}.")
                onImported(result.driver)
            }
            is DriverImportResult.Failure -> ModalDialog.message(activity, "Driver not imported", result.message)
        }
    }

    fun openBrowser(gameScope: Boolean, onInstalled: (GpuDriver, DriverTarget) -> Unit) {
        DriverBrowserDialog(activity, store, ::detectAdreno, gameScope) { driver, target ->
            val where = when (target) {
                DriverTarget.GLOBAL -> "it is the global driver."
                DriverTarget.THIS_GAME -> "it is selected for this game."
                DriverTarget.INSTALL_ONLY -> "pick it under GPU driver to use it."
            }
            showMessage("Installed ${driver.label}; $where")
            onInstalled(driver, target)
        }.show()
    }

    /** GPU model for driver recommendations, detected once via EGL (call off the main thread). */
    @Volatile
    private var adrenoModel: Int? = null
    @Volatile
    private var adrenoProbed = false

    private fun detectAdreno(): Int? {
        if (!adrenoProbed) {
            adrenoModel = AdrenoGpu.detectModel()
            adrenoProbed = true
        }
        return adrenoModel
    }

    companion object {
        const val REQUEST_PICK_DRIVER = 2
        private const val SYSTEM_LABEL = "System driver"
    }
}
