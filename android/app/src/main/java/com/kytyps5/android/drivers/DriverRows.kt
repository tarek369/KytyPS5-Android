package com.kytyps5.android.drivers

import android.content.Context
import android.view.Gravity
import android.view.View
import android.view.ViewGroup
import android.widget.LinearLayout
import android.widget.ProgressBar
import android.content.res.ColorStateList
import com.kytyps5.android.ui.Buttons
import com.kytyps5.android.ui.Shapes
import com.kytyps5.android.ui.Text
import com.kytyps5.android.ui.Theme
import com.kytyps5.android.ui.dp
import java.util.Locale

/** Row views of the driver browser, built from the launcher UI kit. */
object DriverRows {
    fun releaseHeader(context: Context, release: DriverRelease): View {
        val pre = if (release.prerelease) "  ·  pre-release" else ""
        return Text.section(context, "${release.title}  ${release.publishedDate}$pre").apply {
            setPadding(0, context.dp(Theme.SPACE_M), 0, context.dp(Theme.SPACE_XS))
        }
    }

    /** One downloadable package: name and size, the advice for this GPU, and a button that starts the download. */
    fun assetRow(context: Context, asset: DriverAsset, advice: DriverAdvisor.Advice, installedLabel: String?, onGet: () -> Unit): View {
        val badge = advice.verdict.badge.let { if (it.isEmpty()) "" else "$it: " }
        val texts = LinearLayout(context).apply {
            orientation = LinearLayout.VERTICAL
            addView(Text.oneLine(Text.body(context, asset.name)))
            addView(Text.description(context, "${megabytes(asset.size)}  ·  $badge${advice.reason}").apply {
                setTextColor(verdictColor(advice.verdict))
            })
            if (installedLabel != null) addView(Text.description(context, "Installed as $installedLabel").apply { setTextColor(Theme.ACCENT) })
        }
        return LinearLayout(context).apply {
            orientation = LinearLayout.HORIZONTAL
            gravity = Gravity.CENTER_VERTICAL
            val pad = context.dp(Theme.SPACE_M)
            setPadding(pad, context.dp(Theme.SPACE_S), pad, context.dp(Theme.SPACE_S))
            addView(texts, LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f))
            addView(Buttons.secondary(context, if (installedLabel == null) "Get" else "Reinstall") { onGet() }.apply {
                minWidth = context.dp(Theme.TARGET_MIN + Theme.SPACE_L)
            })
            background = Shapes.rounded(context, Theme.PANEL, Theme.RADIUS_M, Theme.LINE, Theme.BORDER)
            layoutParams = LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT).apply {
                topMargin = context.dp(Theme.SPACE_S)
            }
        }
    }

    fun progressBar(context: Context): ProgressBar =
        ProgressBar(context, null, android.R.attr.progressBarStyleHorizontal).apply {
            max = PROGRESS_MAX
            progressTintList = ColorStateList.valueOf(Theme.ACCENT)
            progressBackgroundTintList = ColorStateList.valueOf(Theme.LINE)
            visibility = View.GONE
        }

    const val PROGRESS_MAX = 1000

    fun megabytes(bytes: Long): String = String.format(Locale.US, "%.1f MB", bytes / 1_048_576.0)

    private fun verdictColor(verdict: DriverAdvisor.Verdict): Int = when (verdict) {
        DriverAdvisor.Verdict.RECOMMENDED -> Theme.ACCENT
        DriverAdvisor.Verdict.UNKNOWN -> Theme.TEXT_DIM
        DriverAdvisor.Verdict.AVOID -> Theme.CAUTION
    }
}
