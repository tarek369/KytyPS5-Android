package com.kytyps5.android.ui

import android.content.Context
import android.view.Gravity
import android.widget.LinearLayout
import android.widget.TextView
import com.kytyps5.android.ui.Shapes.asTarget

/** One choice in a [SegmentedControl]. */
data class Segment<T>(val label: String, val value: T)

/**
 * Row of mutually exclusive buttons (one per [Segment]); the selected one is filled with the
 * accent. [onSelect] gets the new value; the control itself holds no state beyond what is shown.
 */
class SegmentedControl<T>(
    context: Context,
    private val segments: List<Segment<T>>,
    selected: T,
    private val onSelect: (T) -> Unit,
) : LinearLayout(context) {
    private var current: T = selected
    private val cells: List<TextView>

    init {
        orientation = HORIZONTAL
        cells = segments.mapIndexed { index, segment -> cell(index, segment) }
        cells.forEach { addView(it, LayoutParams(0, LayoutParams.WRAP_CONTENT, 1f).apply { marginEnd = context.dp(Theme.SPACE_S) }) }
        render()
    }

    private fun cell(index: Int, segment: Segment<T>) = TextView(context).apply {
        text = segment.label
        textSize = Theme.TEXT_OPTION
        typeface = Theme.BODY_MEDIUM
        gravity = Gravity.CENTER
        minHeight = context.dp(Theme.TARGET_MIN)
        setPadding(context.dp(Theme.SPACE_M), 0, context.dp(Theme.SPACE_M), 0)
        setOnClickListener { choose(index) }
    }

    private fun choose(index: Int) {
        val value = segments[index].value
        if (value == current) return
        current = value
        render()
        onSelect(value)
    }

    private fun render() {
        cells.forEachIndexed { index, cell ->
            val selected = segments[index].value == current
            cell.setTextColor(if (selected) Theme.ON_ACCENT else Theme.TEXT)
            cell.asTarget(
                if (selected) Shapes.interactive(context, Theme.ACCENT, Theme.ACCENT_PRESSED, Theme.RADIUS_M)
                else Shapes.interactive(context, Theme.RAISED, Theme.RAISED_PRESSED, Theme.RADIUS_M, Theme.LINE, Theme.BORDER),
            )
            cell.isSelected = selected
        }
    }
}
