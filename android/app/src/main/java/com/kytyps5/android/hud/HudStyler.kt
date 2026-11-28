package com.kytyps5.android.hud

import android.graphics.Color
import android.text.Spannable
import android.text.SpannableStringBuilder
import android.text.style.AbsoluteSizeSpan
import android.text.style.ForegroundColorSpan
import android.text.style.StyleSpan
import android.graphics.Typeface
import java.util.Locale

/**
 * Colours the HUD like CapyPS5's performance overlay (CapyPS5 project, GPL-2.0): the FPS number green
 * from 55, amber from 28, red below, a grey "FPS" and "ms" label, then the other metrics with grey names.
 */
object HudStyler {
    private val LABEL = Color.parseColor("#8A93A6")
    private val TEXT = Color.parseColor("#F1F3F7")
    private val GOOD = Color.parseColor("#4ADE80")
    private val WARN = Color.parseColor("#FACC15")
    private val BAD = Color.parseColor("#F87171")
    private const val GOOD_FPS = 55.0
    private const val WARN_FPS = 28.0
    private const val DETAIL_SP = 11

    fun fpsColor(fps: Double): Int = when {
        fps >= GOOD_FPS -> GOOD
        fps >= WARN_FPS -> WARN
        else -> BAD
    }

    fun render(sample: HudSample): CharSequence {
        val out = SpannableStringBuilder()
        val frames = sample.frames
        val fps = frames?.fps
        append(out, fps?.let { String.format(Locale.US, "%.0f", it) } ?: "--", fps?.let(::fpsColor) ?: LABEL, bold = true)
        append(out, " FPS", LABEL)
        frames?.frameTimeMs?.let {
            append(out, String.format(Locale.US, "  %.1f", it), TEXT)
            append(out, " ms", LABEL)
        }
        HudFormatter.lines(sample).drop(1).forEach { line ->
            out.append('\n')
            val split = line.indexOf(' ')
            val start = out.length
            if (split > 0) {
                append(out, line.substring(0, split), LABEL)
                append(out, line.substring(split), TEXT)
            } else {
                append(out, line, TEXT)
            }
            out.setSpan(AbsoluteSizeSpan(DETAIL_SP, true), start, out.length, Spannable.SPAN_EXCLUSIVE_EXCLUSIVE)
        }
        return out
    }

    private fun append(out: SpannableStringBuilder, text: String, color: Int, bold: Boolean = false) {
        val start = out.length
        out.append(text)
        out.setSpan(ForegroundColorSpan(color), start, out.length, Spannable.SPAN_EXCLUSIVE_EXCLUSIVE)
        if (bold) out.setSpan(StyleSpan(Typeface.BOLD), start, out.length, Spannable.SPAN_EXCLUSIVE_EXCLUSIVE)
    }
}
