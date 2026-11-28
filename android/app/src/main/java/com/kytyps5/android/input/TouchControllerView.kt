/*
 * Look (small translucent dark controls with thin light outlines, cyan pressed state, coloured face
 * symbols, round D-pad arrows) and default placement follow CapyPS5's on-screen DualSense
 * (CapyPS5 project, GPL-2.0).
 *
 * Multi-touch handling (one owner control per pointer, sticks/D-pad tracking their finger until it
 * lifts) follows the Dolphin/Vita3K InputOverlay and RPCSX PadOverlay designs (GPL-2.0-or-later /
 * GPL-2.0); controls are drawn as vectors instead of bitmaps.
 */
package com.kytyps5.android.input

import android.annotation.SuppressLint
import android.content.Context
import android.graphics.Canvas
import android.graphics.Color
import android.graphics.DashPathEffect
import android.graphics.Paint
import android.graphics.Path
import android.graphics.RectF
import android.view.HapticFeedbackConstants
import android.view.MotionEvent
import android.view.View

/**
 * PS-style on-screen controller. In play mode every touch is consumed (so SDL's tap-to-Cross
 * fallback never fires) and the combined [PadState] goes to [onPadState]. In edit mode controls
 * are dragged to new positions and the selection is reported for the editor bar.
 */
@SuppressLint("ViewConstructor")
class TouchControllerView(
    context: Context,
    private val onPadState: (PadState) -> Unit,
) : View(context) {

    var layout: OverlayLayout = OverlayLayout.DEFAULT
        set(value) {
            field = value
            boxes = emptyMap()
            invalidate()
        }

    var editMode: Boolean = false
        set(value) {
            field = value
            boxes = emptyMap()
            releaseAll()
            selected = null
            invalidate()
        }

    var selected: OverlayControl? = null
        private set(value) {
            field = value
            onSelectionChanged(value)
        }

    var onSelectionChanged: (OverlayControl?) -> Unit = {}
    var onLayoutEdited: (OverlayLayout) -> Unit = {}

    /** The menu control was pressed (play mode only). */
    var onMenu: () -> Unit = {}

    private var boxes: Map<OverlayControl, ControlBox> = emptyMap()
    private val touches = LinkedHashMap<Int, Touch>()
    private var state = PadState.NEUTRAL
    private var dragDx = 0f
    private var dragDy = 0f

    private val fill = Paint(Paint.ANTI_ALIAS_FLAG).apply { style = Paint.Style.FILL }
    private val stroke = Paint(Paint.ANTI_ALIAS_FLAG).apply { style = Paint.Style.STROKE }
    private val text = Paint(Paint.ANTI_ALIAS_FLAG).apply { textAlign = Paint.Align.CENTER; isFakeBoldText = true }
    private val dashed = DashPathEffect(floatArrayOf(12f, 10f), 0f)
    private val rect = RectF()
    private val path = Path()

    private fun currentBoxes(): Map<OverlayControl, ControlBox> {
        if (boxes.isEmpty() && width > 0 && height > 0) {
            boxes = OverlayGeometry.boxes(layout, width.toFloat(), height.toFloat(), includeHidden = editMode)
        }
        return boxes
    }

    override fun onSizeChanged(w: Int, h: Int, oldw: Int, oldh: Int) {
        boxes = emptyMap()
    }

    /** Lifts every finger, e.g. when the overlay is hidden or the activity pauses. */
    fun releaseAll() {
        touches.clear()
        publish()
    }

    @SuppressLint("ClickableViewAccessibility")
    override fun onTouchEvent(event: MotionEvent): Boolean {
        if (editMode) {
            onEditTouch(event)
        } else {
            onPlayTouch(event)
        }
        return true
    }

    private fun onPlayTouch(event: MotionEvent) {
        val all = currentBoxes()
        when (event.actionMasked) {
            MotionEvent.ACTION_DOWN, MotionEvent.ACTION_POINTER_DOWN -> {
                // A fresh gesture: drop fingers whose UP was never delivered.
                if (event.actionMasked == MotionEvent.ACTION_DOWN) touches.clear()
                val i = event.actionIndex
                val control = OverlayGeometry.hit(all, event.getX(i), event.getY(i))
                if (control != null) {
                    touches[event.getPointerId(i)] = Touch(control, event.getX(i), event.getY(i))
                    performHapticFeedback(HapticFeedbackConstants.VIRTUAL_KEY)
                    if (control == OverlayControl.MENU) post { onMenu() }
                }
            }
            MotionEvent.ACTION_MOVE -> for (i in 0 until event.pointerCount) {
                val id = event.getPointerId(i)
                touches[id]?.let { touches[id] = it.copy(x = event.getX(i), y = event.getY(i)) }
            }
            MotionEvent.ACTION_UP, MotionEvent.ACTION_POINTER_UP -> touches.remove(event.getPointerId(event.actionIndex))
            MotionEvent.ACTION_CANCEL -> touches.clear()
        }
        publish()
    }

    private fun publish() {
        val next = OverlayGeometry.padState(currentBoxes(), touches.values)
        if (next != state) {
            state = next
            onPadState(next)
        }
        invalidate()
    }

    private fun onEditTouch(event: MotionEvent) {
        val all = currentBoxes()
        when (event.actionMasked) {
            MotionEvent.ACTION_DOWN -> {
                val control = OverlayGeometry.hit(all, event.x, event.y)
                selected = control
                control?.let { all[it] }?.let { box ->
                    dragDx = event.x - box.centerX
                    dragDy = event.y - box.centerY
                }
                invalidate()
            }
            MotionEvent.ACTION_MOVE -> {
                val control = selected ?: return
                val p = layout.placement(control)
                layout = layout.with(control, p.copy(x = (event.x - dragDx) / width, y = (event.y - dragDy) / height))
            }
            MotionEvent.ACTION_UP, MotionEvent.ACTION_CANCEL -> if (selected != null) onLayoutEdited(layout)
        }
    }

    override fun onDraw(canvas: Canvas) {
        val alpha = (layout.opacity * 255).toInt()
        currentBoxes().forEach { (control, box) ->
            val visible = layout.placement(control).visible
            val pressed = isPressed(control)
            stroke.pathEffect = if (visible) null else dashed
            val a = if (visible) alpha else alpha / 2
            when (control.kind) {
                ControlKind.BUTTON -> drawFaceButton(canvas, control, box, pressed, a)
                ControlKind.SHOULDER, ControlKind.TRIGGER, ControlKind.PILL -> drawPill(canvas, control, box, pressed, a)
                ControlKind.DPAD -> drawDpad(canvas, box, a)
                ControlKind.STICK -> drawStick(canvas, control, box, a)
            }
            if (editMode && control == selected) {
                stroke.pathEffect = null
                stroke.color = SELECTION
                stroke.strokeWidth = 4f
                rect.set(box.left - 6, box.top - 6, box.right + 6, box.bottom + 6)
                canvas.drawRect(rect, stroke)
            }
        }
    }

    private fun isPressed(control: OverlayControl): Boolean = touches.values.any { it.control == control }

    private fun paint(paint: Paint, color: Int, alpha: Int) {
        paint.color = color
        paint.alpha = Color.alpha(color) * alpha / OPAQUE
    }

    private fun base(canvas: Canvas, box: ControlBox, pressed: Boolean, alpha: Int, radius: Float) {
        paint(fill, if (pressed) PRESSED_FILL else IDLE_FILL, alpha)
        paint(stroke, if (pressed) PRESSED_COLOR else IDLE_STROKE, alpha)
        stroke.strokeWidth = resources.displayMetrics.density
        rect.set(box.left, box.top, box.right, box.bottom)
        canvas.drawRoundRect(rect, radius, radius, fill)
        canvas.drawRoundRect(rect, radius, radius, stroke)
    }

    private fun drawFaceButton(canvas: Canvas, control: OverlayControl, box: ControlBox, pressed: Boolean, alpha: Int) {
        base(canvas, box, pressed, alpha, box.height / 2f)
        val r = box.width * 0.26f
        val cx = box.centerX
        val cy = box.centerY
        stroke.strokeWidth = box.width * 0.09f
        val symbol = when (control) {
            OverlayControl.CROSS -> CROSS_COLOR
            OverlayControl.CIRCLE -> CIRCLE_COLOR
            OverlayControl.SQUARE -> SQUARE_COLOR
            OverlayControl.TRIANGLE -> TRIANGLE_COLOR
            else -> Color.WHITE
        }
        paint(stroke, if (pressed) PRESSED_COLOR else symbol, alpha)
        when (control) {
            OverlayControl.CROSS -> {
                canvas.drawLine(cx - r, cy - r, cx + r, cy + r, stroke)
                canvas.drawLine(cx - r, cy + r, cx + r, cy - r, stroke)
            }
            OverlayControl.CIRCLE -> canvas.drawCircle(cx, cy, r, stroke)
            OverlayControl.SQUARE -> canvas.drawRect(cx - r * 0.85f, cy - r * 0.85f, cx + r * 0.85f, cy + r * 0.85f, stroke)
            OverlayControl.TRIANGLE -> {
                path.reset()
                path.moveTo(cx, cy - r)
                path.lineTo(cx + r * 0.95f, cy + r * 0.7f)
                path.lineTo(cx - r * 0.95f, cy + r * 0.7f)
                path.close()
                canvas.drawPath(path, stroke)
            }
            OverlayControl.MENU -> {
                stroke.strokeWidth = box.width * 0.07f
                listOf(-r * 0.6f, 0f, r * 0.6f).forEach { dy -> canvas.drawLine(cx - r * 0.8f, cy + dy, cx + r * 0.8f, cy + dy, stroke) }
            }
            else -> label(canvas, control.label, box, pressed, alpha)
        }
    }

    private fun drawPill(canvas: Canvas, control: OverlayControl, box: ControlBox, pressed: Boolean, alpha: Int) {
        val touchpad = control == OverlayControl.TOUCHPAD
        // The touchpad is a rounded rectangle (16 dp radius on a 96 dp tall pad); the rest are pills.
        base(canvas, box, pressed, alpha, if (touchpad) box.height * TOUCHPAD_RADIUS else box.height / 2f)
        // The touchpad is taller than the CREATE/OPTIONS pills, so size its text from the pill height.
        val textHeight = if (touchpad) box.height * PILL_HEIGHT_RATIO else box.height
        label(canvas, control.label, box, pressed, alpha, dim = touchpad, textHeight = textHeight)
    }

    private fun label(canvas: Canvas, value: String, box: ControlBox, pressed: Boolean, alpha: Int, dim: Boolean = false, textHeight: Float = box.height) {
        paint(text, if (pressed) PRESSED_COLOR else if (dim) TOUCHPAD_LABEL else Color.WHITE, alpha)
        text.textSize = minOf(textHeight * 0.42f, box.width * 0.9f / value.length.coerceAtLeast(2) * 1.7f)
        canvas.drawText(value, box.centerX, box.centerY - (text.ascent() + text.descent()) / 2f, text)
    }

    /** Four round arrow buttons around the centre, as in CapyPS5; hit testing is still the thirds rule. */
    private fun drawDpad(canvas: Canvas, box: ControlBox, alpha: Int) {
        val third = box.width / 3f
        val arms = listOf(
            Triple(PadButton.UP, box.centerX, box.top + third / 2f),
            Triple(PadButton.DOWN, box.centerX, box.bottom - third / 2f),
            Triple(PadButton.LEFT, box.left + third / 2f, box.centerY),
            Triple(PadButton.RIGHT, box.right - third / 2f, box.centerY),
        )
        arms.forEach { (direction, cx, cy) ->
            val pressed = direction in state.buttons
            base(canvas, ControlBox(cx, cy, third, third), pressed, alpha, third / 2f)
            paint(fill, if (pressed) PRESSED_COLOR else Color.WHITE, alpha)
            val a = third * 0.2f
            path.reset()
            when (direction) {
                PadButton.UP -> { path.moveTo(cx, cy - a); path.lineTo(cx + a, cy + a); path.lineTo(cx - a, cy + a) }
                PadButton.DOWN -> { path.moveTo(cx, cy + a); path.lineTo(cx + a, cy - a); path.lineTo(cx - a, cy - a) }
                PadButton.LEFT -> { path.moveTo(cx - a, cy); path.lineTo(cx + a, cy - a); path.lineTo(cx + a, cy + a) }
                else -> { path.moveTo(cx + a, cy); path.lineTo(cx - a, cy - a); path.lineTo(cx - a, cy + a) }
            }
            path.close()
            canvas.drawPath(path, fill)
        }
    }

    private fun drawStick(canvas: Canvas, control: OverlayControl, box: ControlBox, alpha: Int) {
        val radius = box.width / 2f
        paint(fill, STICK_FILL, alpha)
        paint(stroke, IDLE_STROKE, alpha)
        stroke.strokeWidth = 2f
        canvas.drawCircle(box.centerX, box.centerY, radius, fill)
        canvas.drawCircle(box.centerX, box.centerY, radius, stroke)
        val touch = touches.values.lastOrNull { it.control == control }
        val (kx, ky) = touch?.let { PadGeometry.knobOffset(it.x - box.centerX, it.y - box.centerY, radius * 0.6f) } ?: (0f to 0f)
        paint(fill, KNOB_FILL, alpha)
        canvas.drawCircle(box.centerX + kx, box.centerY + ky, radius * KNOB_RATIO, fill)
    }

    private companion object {
        const val OPAQUE = 255
        const val KNOB_RATIO = 0.42f
        const val TOUCHPAD_RADIUS = 0.167f
        /** CREATE/OPTIONS pill height over the touchpad height (see OverlayGeometry.shapeOf). */
        const val PILL_HEIGHT_RATIO = 0.75f
        // CapyPS5's controller colours.
        val IDLE_FILL = Color.argb(0x66, 0x22, 0x2A, 0x3A)
        val PRESSED_FILL = Color.argb(0x99, 0x44, 0x66, 0xAA)
        val STICK_FILL = Color.argb(0x44, 0x22, 0x2A, 0x3A)
        val KNOB_FILL = Color.argb(0x99, 0xAA, 0xBB, 0xDD)
        val IDLE_STROKE = Color.argb(0x44, 0xFF, 0xFF, 0xFF)
        val PRESSED_COLOR = Color.rgb(0x00, 0xE5, 0xFF)
        val TOUCHPAD_LABEL = Color.argb(0x88, 0xFF, 0xFF, 0xFF)
        val SELECTION = Color.rgb(255, 196, 0)
        val CROSS_COLOR = Color.rgb(0x41, 0x69, 0xE1)
        val CIRCLE_COLOR = Color.rgb(0xFF, 0x45, 0x00)
        val SQUARE_COLOR = Color.rgb(0xFF, 0x69, 0xB4)
        val TRIANGLE_COLOR = Color.rgb(0x00, 0xFF, 0x7F)
    }
}
