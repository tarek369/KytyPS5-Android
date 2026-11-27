package com.kytyps5.android.ui

import android.content.Context
import android.graphics.Typeface
import android.text.TextUtils
import android.view.Gravity
import android.widget.TextView

/** Text styles of the type scale. */
object Text {
    fun display(context: Context, text: String) = styled(context, text, Theme.TEXT_DISPLAY, Theme.TEXT, Theme.DISPLAY).apply {
        letterSpacing = Theme.TRACKING_DISPLAY
    }

    fun title(context: Context, text: String) = styled(context, text, Theme.TEXT_TITLE, Theme.TEXT, Theme.DISPLAY)

    /** UPPERCASE option / section name, as in the settings panel. */
    fun option(context: Context, text: String) =
        styled(context, text.uppercase(), Theme.TEXT_OPTION, Theme.TEXT, Theme.DISPLAY).apply {
            letterSpacing = Theme.TRACKING_CAPS
        }

    fun section(context: Context, text: String) =
        styled(context, text.uppercase(), Theme.TEXT_SECTION, Theme.ACCENT, Theme.DISPLAY).apply {
            letterSpacing = Theme.TRACKING_CAPS
        }

    fun body(context: Context, text: String, color: Int = Theme.TEXT) = styled(context, text, Theme.TEXT_BODY, color, Theme.BODY)

    /** One-line plain explanation under an option title. */
    fun description(context: Context, text: String) =
        styled(context, text, Theme.TEXT_CAPTION, Theme.TEXT_DIM, Theme.BODY).apply {
            setLineSpacing(0f, LINE_SPACING)
        }

    fun mono(context: Context, text: String, color: Int = Theme.TEXT_DIM) = styled(context, text, Theme.TEXT_CAPTION, color, Theme.MONO)

    fun oneLine(view: TextView): TextView = view.apply {
        maxLines = 1
        ellipsize = TextUtils.TruncateAt.END
    }

    private const val LINE_SPACING = 1.15f

    private fun styled(context: Context, text: String, sizeSp: Float, color: Int, face: Typeface) = TextView(context).apply {
        this.text = text
        textSize = sizeSp
        setTextColor(color)
        typeface = face
        gravity = Gravity.START or Gravity.CENTER_VERTICAL
        includeFontPadding = false
    }
}
