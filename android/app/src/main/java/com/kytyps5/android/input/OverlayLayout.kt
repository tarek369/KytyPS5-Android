/*
 * Normalised, immutable overlay layout with global + per-game scopes, adapted from Vita3K's Android
 * overlay (android/.../overlay/OverlayLayout.kt, OverlayStore.kt; Vita3K project, GPL-2.0).
 */
package com.kytyps5.android.input

import org.json.JSONException
import org.json.JSONObject

/** How a control is drawn and how touches on it are interpreted. */
enum class ControlKind { BUTTON, SHOULDER, TRIGGER, DPAD, STICK, PILL }

/**
 * Every on-screen control with its default centre (fractions of view width/height) and size
 * (fraction of the view's shorter side). Defaults target a landscape tablet.
 */
enum class OverlayControl(
    val kind: ControlKind,
    val label: String,
    val defaultX: Float,
    val defaultY: Float,
    val defaultSize: Float,
    val defaultVisible: Boolean = true,
) {
    // Default layout after CapyPS5's on-screen DualSense (github.com/Ghael-V/CapyPS5, GPL-2.0): small
    // controls hugging the bottom corners so the game stays visible, shoulders just above the sticks,
    // Create / touchpad / Options / menu centred at the top.
    DPAD(ControlKind.DPAD, "D-pad", 0.067f, 0.888f, 0.13f),
    LEFT_STICK(ControlKind.STICK, "Left stick", 0.17f, 0.891f, 0.127f),
    RIGHT_STICK(ControlKind.STICK, "Right stick", 0.823f, 0.891f, 0.127f),
    TRIANGLE(ControlKind.BUTTON, "Triangle", 0.93f, 0.84f, 0.04f),
    CROSS(ControlKind.BUTTON, "Cross", 0.93f, 0.928f, 0.04f),
    SQUARE(ControlKind.BUTTON, "Square", 0.896f, 0.884f, 0.04f),
    CIRCLE(ControlKind.BUTTON, "Circle", 0.964f, 0.884f, 0.04f),
    L1(ControlKind.SHOULDER, "L1", 0.095f, 0.789f, 0.05f),
    L2(ControlKind.TRIGGER, "L2", 0.04f, 0.789f, 0.05f),
    R1(ControlKind.SHOULDER, "R1", 0.905f, 0.789f, 0.05f),
    R2(ControlKind.TRIGGER, "R2", 0.96f, 0.789f, 0.05f),
    L3(ControlKind.BUTTON, "L3", 0.43f, 0.93f, 0.05f, defaultVisible = false),
    R3(ControlKind.BUTTON, "R3", 0.57f, 0.93f, 0.05f, defaultVisible = false),
    CREATE(ControlKind.PILL, "CREATE", 0.36f, 0.034f, 0.043f),
    TOUCHPAD(ControlKind.PILL, "TOUCHPAD", 0.481f, 0.069f, 0.102f),
    OPTIONS(ControlKind.PILL, "OPTIONS", 0.603f, 0.034f, 0.043f),
    /** Opens the in-game menu instead of pressing a pad button. */
    MENU(ControlKind.BUTTON, "Menu", 0.654f, 0.034f, 0.04f),
    ;

    /** The pad button this control presses (sticks/D-pad report through axes and directions). */
    val button: PadButton?
        get() = when (this) {
            TRIANGLE -> PadButton.TRIANGLE
            CROSS -> PadButton.CROSS
            SQUARE -> PadButton.SQUARE
            CIRCLE -> PadButton.CIRCLE
            L1 -> PadButton.L1
            R1 -> PadButton.R1
            L3 -> PadButton.L3
            R3 -> PadButton.R3
            OPTIONS -> PadButton.OPTIONS
            // CapyPS5 sends Create as the pad's Select button; the touchpad press does the same here.
            TOUCHPAD, CREATE -> PadButton.TOUCHPAD
            else -> null
        }

    val trigger: PadAxis?
        get() = when (this) {
            L2 -> PadAxis.L2
            R2 -> PadAxis.R2
            else -> null
        }

    val defaultPlacement: ControlPlacement get() = ControlPlacement(defaultX, defaultY, 1f, defaultVisible)
}

data class ControlPlacement(val x: Float, val y: Float, val scale: Float, val visible: Boolean) {
    fun normalized(): ControlPlacement = copy(
        x = x.finiteIn(0f, 1f, 0.5f),
        y = y.finiteIn(0f, 1f, 0.5f),
        scale = scale.finiteIn(MIN_SCALE, MAX_SCALE, 1f),
    )

    companion object {
        const val MIN_SCALE = 0.5f
        const val MAX_SCALE = 2.5f
    }
}

data class OverlayLayout(
    val placements: Map<OverlayControl, ControlPlacement> = emptyMap(),
    val opacity: Float = DEFAULT_OPACITY,
) {
    fun placement(control: OverlayControl): ControlPlacement = placements[control] ?: control.defaultPlacement

    fun with(control: OverlayControl, placement: ControlPlacement): OverlayLayout =
        copy(placements = placements + (control to placement.normalized()))

    fun withOpacity(value: Float): OverlayLayout = copy(opacity = value.finiteIn(MIN_OPACITY, 1f, DEFAULT_OPACITY))

    fun toJson(): String {
        val controls = JSONObject()
        placements.forEach { (control, p) ->
            controls.put(
                control.name,
                JSONObject().put("x", p.x.toDouble()).put("y", p.y.toDouble())
                    .put("scale", p.scale.toDouble()).put("visible", p.visible),
            )
        }
        return JSONObject().put("version", VERSION).put("opacity", opacity.toDouble()).put("controls", controls).toString()
    }

    companion object {
        const val VERSION = 1
        const val DEFAULT_OPACITY = 0.65f
        const val MIN_OPACITY = 0.1f
        val DEFAULT = OverlayLayout()

        /** Parses [toJson] output; unknown controls are skipped, bad values clamped, garbage -> null. */
        fun fromJson(json: String): OverlayLayout? = try {
            val root = JSONObject(json)
            val controls = root.optJSONObject("controls") ?: JSONObject()
            val placements = OverlayControl.entries.mapNotNull { control ->
                val obj = controls.optJSONObject(control.name) ?: return@mapNotNull null
                control to ControlPlacement(
                    x = obj.optDouble("x", control.defaultX.toDouble()).toFloat(),
                    y = obj.optDouble("y", control.defaultY.toDouble()).toFloat(),
                    scale = obj.optDouble("scale", 1.0).toFloat(),
                    visible = obj.optBoolean("visible", control.defaultVisible),
                ).normalized()
            }.toMap()
            OverlayLayout(placements).withOpacity(root.optDouble("opacity", DEFAULT_OPACITY.toDouble()).toFloat())
        } catch (e: JSONException) {
            null
        }
    }
}

private fun Float.finiteIn(min: Float, max: Float, fallback: Float): Float =
    if (isFinite()) coerceIn(min, max) else fallback
