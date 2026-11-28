package com.kytyps5.android.drivers

import android.app.Activity
import android.app.Dialog
import android.view.ViewGroup
import android.widget.LinearLayout
import android.widget.ProgressBar
import android.widget.TextView
import com.kytyps5.android.DriverImportResult
import com.kytyps5.android.GpuDriver
import com.kytyps5.android.GpuDriverStore
import com.kytyps5.android.ui.Buttons
import com.kytyps5.android.ui.Card
import com.kytyps5.android.ui.ModalDialog
import com.kytyps5.android.ui.OptionRow
import com.kytyps5.android.ui.Text
import com.kytyps5.android.ui.Theme
import com.kytyps5.android.ui.dp
import java.io.File
import java.io.IOException
import java.util.concurrent.ExecutorService
import java.util.concurrent.Executors
import java.util.concurrent.RejectedExecutionException
import java.util.concurrent.atomic.AtomicBoolean

/** Where a freshly installed driver is put to use. */
enum class DriverTarget { INSTALL_ONLY, GLOBAL, THIS_GAME }

/**
 * Online driver browser built from the launcher UI kit: pick a source repository, see its releases
 * with advice for this GPU (see [DriverAdvisor]), download one with a progress bar and sha256
 * verification, then install it and choose whether it becomes the global driver or this game's.
 * Flow after RPCSX-UI-Android's GpuDriversScreen (GPL-2.0) and CapyPS5's DriverDownloadScreen
 * (github.com/Ghael-V/CapyPS5, GPL-2.0).
 */
class DriverBrowserDialog(
    private val activity: Activity,
    private val store: GpuDriverStore,
    private val adrenoModel: () -> Int?,
    /** True when opened from a game's settings, which adds the "this game" choice. */
    private val gameScope: Boolean,
    private val onInstalled: (GpuDriver, DriverTarget) -> Unit,
) {
    private val repos = DriverRepo.forDevice(DriverRepo.isQualcomm(android.os.Build.SOC_MANUFACTURER, android.os.Build.HARDWARE, android.os.Build.BOARD))
    private val catalog = DriverCatalog(ReleaseCache(File(activity.cacheDir, CACHE_DIR)), GitHubReleaseSource())
    private val downloader = DriverDownloader(File(activity.cacheDir, DOWNLOAD_DIR))
    private val cancelled = AtomicBoolean(false)
    private val worker: ExecutorService = Executors.newSingleThreadExecutor()

    private lateinit var status: TextView
    private lateinit var progress: ProgressBar
    private lateinit var sourceButton: TextView
    private lateinit var list: LinearLayout
    private var repo: DriverRepo = repos.first()
    private var request = 0
    private var busy = false
    @Volatile
    private var model: Int? = null

    fun show(): Dialog {
        status = Text.description(activity, "")
        progress = DriverRows.progressBar(activity)
        list = LinearLayout(activity).apply { orientation = LinearLayout.VERTICAL }
        sourceButton = Buttons.secondary(activity, repo.label) { chooseSource() }
        val buttons = LinearLayout(activity).apply {
            orientation = LinearLayout.HORIZONTAL
            addView(sourceButton, LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f))
            addView(Buttons.secondary(activity, "Refresh") { load(forceRefresh = true) }, LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT,
            ).apply { marginStart = activity.dp(Theme.SPACE_S) })
        }
        val content = LinearLayout(activity).apply {
            orientation = LinearLayout.VERTICAL
            addView(buttons)
            addView(status, topMargin())
            addView(progress, LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, activity.dp(Theme.SPACE_S)).apply {
                topMargin = activity.dp(Theme.SPACE_S)
            })
            addView(list)
        }
        val dialog = ModalDialog(activity, "Download GPU drivers").content(content).secondary("Close").onDismiss {
            cancelled.set(true)
            worker.shutdown()
        }.show()
        load(forceRefresh = false)
        return dialog
    }

    private fun chooseSource() {
        val column = LinearLayout(activity).apply { orientation = LinearLayout.VERTICAL }
        var dialog: Dialog? = null
        repos.forEach { candidate ->
            column.addView(Card.choice(activity, candidate.label, candidate.slug, candidate == repo) {
                repo = candidate
                sourceButton.text = candidate.label
                dialog?.dismiss()
                load(forceRefresh = false)
            })
        }
        dialog = ModalDialog(activity, "Driver source").content(column).secondary("Close").show()
    }

    private fun load(forceRefresh: Boolean) {
        val current = ++request
        val target = repo
        status.text = "Loading ${target.slug}..."
        list.removeAllViews()
        background {
            if (model == null) model = adrenoModel()
            val result = catalog.releases(target, forceRefresh)
            onUi { if (current == request) render(result) }
        }
    }

    private fun render(result: CatalogResult) {
        list.removeAllViews()
        val gpu = model?.let { "Adreno $it" } ?: "GPU not detected"
        when (result) {
            is CatalogResult.Failure -> status.text = "$gpu  ·  ${result.message}"
            is CatalogResult.Releases -> {
                val source = if (result.fromCache) "cached" else "live"
                status.text = listOfNotNull("$gpu  ·  ${result.releases.size} releases ($source)", result.note).joinToString("\n")
                if (result.releases.isEmpty()) list.addView(OptionRow.note(activity, "No driver packages in this source."))
                result.releases.forEach(::addRelease)
            }
        }
    }

    private fun addRelease(release: DriverRelease) {
        list.addView(DriverRows.releaseHeader(activity, release))
        release.assets
            .map { it to DriverAdvisor.advise(model, release.tag, it.name) }
            .sortedBy { it.second.verdict.rank }
            .forEach { (asset, advice) ->
                val installed = store.list().firstOrNull { it.matchesAsset(asset.name) }?.label
                list.addView(DriverRows.assetRow(activity, asset, advice, installed) { download(asset) })
            }
    }

    private fun GpuDriver.matchesAsset(assetName: String): Boolean =
        assetName.removeSuffix(".zip").removeSuffix(".adpkg").equals(id, ignoreCase = true)

    private fun download(asset: DriverAsset) {
        if (busy) {
            status.text = "Wait for the current download or install to finish."
            return
        }
        busy = true
        progress.visibility = android.view.View.VISIBLE
        progress.progress = 0
        status.text = "Downloading ${asset.name}..."
        background {
            var lastPermille = -1
            val result = downloader.download(
                asset,
                onProgress = { done, total ->
                    val permille = if (total > 0) (done * DriverRows.PROGRESS_MAX / total).toInt() else 0
                    if (permille != lastPermille) {
                        lastPermille = permille
                        onUi { progress.progress = permille; status.text = "Downloading ${asset.name}... ${permille / 10}%" }
                    }
                },
                isCancelled = cancelled::get,
            )
            onUi(orElse = { (result as? DownloadResult.Done)?.file?.delete() }) {
                progress.visibility = android.view.View.GONE
                when (result) {
                    is DownloadResult.Failure -> {
                        busy = false
                        status.text = result.message
                    }
                    is DownloadResult.Done -> confirmInstall(asset, result)
                }
            }
        }
    }

    private fun confirmInstall(asset: DriverAsset, done: DownloadResult.Done) {
        status.text = "Downloaded ${asset.name}."
        val check = when (done.verified) {
            true -> "Matches the sha256 GitHub published."
            null -> "GitHub published no checksum for this file."
            false -> "Checksum mismatch."
        }
        val dialog = ModalDialog(activity, "Install ${asset.name}?")
            .content(Text.body(activity, "sha256 ${done.sha256}\n$check", Theme.TEXT_DIM))
        var chosen = false
        fun pick(target: DriverTarget) = { _: Dialog -> chosen = true; install(done.file, target) }
        dialog.secondary("Install only", pick(DriverTarget.INSTALL_ONLY))
        if (gameScope) dialog.secondary("Use for this game", pick(DriverTarget.THIS_GAME))
        dialog.primary("Use for all games") { chosen = true; install(done.file, DriverTarget.GLOBAL); true }
        dialog.onDismiss {
            if (!chosen) {
                done.file.delete()
                busy = false
            }
        }.show()
    }

    private fun install(file: File, target: DriverTarget) {
        status.text = "Installing..."
        background {
            val result = try {
                file.inputStream().use(store::import)
            } catch (e: IOException) {
                DriverImportResult.Failure("Could not read ${file.name}: ${e.message}")
            } finally {
                file.delete()
            }
            // The outcome must reach the launcher even if this dialog was closed meanwhile.
            activity.runOnUiThread {
                busy = false
                if (activity.isDestroyed) return@runOnUiThread
                when (result) {
                    is DriverImportResult.Imported -> {
                        status.text = "Installed ${result.driver.label}."
                        onInstalled(result.driver, target)
                        if (!cancelled.get()) load(forceRefresh = false)
                    }
                    is DriverImportResult.Failure -> status.text = result.message
                }
            }
        }
    }

    /** Runs [task] off the UI thread; after the dialog closed (executor shut down) it is skipped. */
    private fun background(task: () -> Unit) {
        try {
            worker.execute(task)
        } catch (e: RejectedExecutionException) {
            busy = false
        }
    }

    /** Runs [block] on the UI thread unless the dialog or activity has gone away meanwhile. */
    private fun onUi(orElse: () -> Unit = {}, block: () -> Unit) {
        activity.runOnUiThread {
            if (cancelled.get() || activity.isFinishing || activity.isDestroyed) orElse() else block()
        }
    }

    private fun topMargin() = LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT).apply {
        topMargin = activity.dp(Theme.SPACE_S)
    }

    private companion object {
        const val CACHE_DIR = "driver_catalog"
        const val DOWNLOAD_DIR = "driver_downloads"
    }
}
