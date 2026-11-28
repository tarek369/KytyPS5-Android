package com.kytyps5.android.library

import android.content.Context
import android.graphics.Color
import android.graphics.LinearGradient
import android.graphics.Shader
import android.graphics.drawable.GradientDrawable
import android.graphics.drawable.PaintDrawable
import android.graphics.drawable.ShapeDrawable
import android.view.View
import android.view.ViewGroup
import android.widget.FrameLayout
import android.widget.ImageView
import com.kytyps5.android.GameEntry
import com.kytyps5.android.ui.Theme

/**
 * Full-bleed key art of the selected game behind the whole library, as in CapyPS5's home screen: the art
 * (sce_sys pic1 / pic0 / icon) at 60 % opacity, crossfading when the selection changes, under a
 * horizontal scrim that darkens the left (text side) and a vertical one that melts the bottom into the
 * background. Without art a soft blue glow stands in.
 */
class KeyArtBackground(private val context: Context, private val art: CoverLoader) {
    private val fallback = View(context).apply {
        background = GradientDrawable().apply {
            gradientType = GradientDrawable.RADIAL_GRADIENT
            gradientRadius = context.resources.displayMetrics.widthPixels * GLOW_RADIUS
            setGradientCenter(GLOW_X, GLOW_Y)
            colors = intArrayOf(Theme.ACCENT_SOFT, Theme.INK)
        }
    }
    private val layers = listOf(newLayer(), newLayer())
    private var top = 0
    private var shown: String? = null

    /** Fallback glow and the two art layers; the scrims sit above this holder. */
    private val holder = FrameLayout(context).apply {
        addView(fallback, match())
        layers.forEach { addView(it, match()) }
    }

    val root: View = FrameLayout(context).apply {
        setBackgroundColor(Theme.INK)
        addView(holder, match())
        addView(scrim(horizontal = true, 0f to LEFT_SCRIM, HORIZONTAL_FADE_END to RIGHT_SCRIM), match())
        addView(scrim(horizontal = false, VERTICAL_FADE_START to Color.TRANSPARENT, 1f to Theme.INK), match())
    }

    /** Crossfades to the art of [game]; null shows the fallback glow. */
    fun show(game: GameEntry?) {
        val file = game?.heroArt
        val key = file?.absolutePath
        if (key == shown) return
        shown = key
        val next = layers[1 - top]
        val previous = layers[top]
        top = 1 - top
        next.animate().cancel()
        previous.animate().cancel()
        next.alpha = 0f
        next.bringToFront()
        art.load(file, next) { next.setImageDrawable(null) }
        next.animate().alpha(if (file == null) 0f else ART_ALPHA).setDuration(CROSSFADE_MS).start()
        previous.animate().alpha(0f).setDuration(CROSSFADE_MS).start()
    }

    private fun newLayer() = ImageView(context).apply {
        scaleType = ImageView.ScaleType.CENTER_CROP
        alpha = 0f
    }

    private fun match() = FrameLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT)

    private fun scrim(horizontal: Boolean, vararg stops: Pair<Float, Int>): View = View(context).apply {
        val positions = stops.map { it.first }.toFloatArray()
        val colors = stops.map { it.second }.toIntArray()
        background = PaintDrawable().apply {
            shape = android.graphics.drawable.shapes.RectShape()
            shaderFactory = object : ShapeDrawable.ShaderFactory() {
                override fun resize(width: Int, height: Int): Shader =
                    if (horizontal) LinearGradient(0f, 0f, width.toFloat(), 0f, colors, positions, Shader.TileMode.CLAMP)
                    else LinearGradient(0f, 0f, 0f, height.toFloat(), colors, positions, Shader.TileMode.CLAMP)
            }
        }
    }

    private companion object {
        const val ART_ALPHA = 0.6f
        const val CROSSFADE_MS = 350L
        const val GLOW_RADIUS = 0.7f
        const val GLOW_X = 0.7f
        const val GLOW_Y = 0.35f
        /** CapyPS5's scrims: 0xEE07090E fading to 0x2207090E at 65 % of the width; clear to background from 55 % of the height. */
        val LEFT_SCRIM = Color.parseColor("#EE07090E")
        val RIGHT_SCRIM = Color.parseColor("#2207090E")
        const val HORIZONTAL_FADE_END = 0.65f
        const val VERTICAL_FADE_START = 0.55f
    }
}
