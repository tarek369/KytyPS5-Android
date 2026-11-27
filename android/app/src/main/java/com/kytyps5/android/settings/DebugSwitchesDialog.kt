package com.kytyps5.android.settings

import android.app.Activity
import android.text.Editable
import android.text.InputType
import android.text.TextWatcher
import android.view.Gravity
import android.widget.EditText
import android.widget.LinearLayout
import com.kytyps5.android.diagnostics.DebugSwitches
import com.kytyps5.android.ui.ModalDialog
import com.kytyps5.android.ui.OptionRow
import com.kytyps5.android.ui.Shapes
import com.kytyps5.android.ui.Text
import com.kytyps5.android.ui.Theme
import com.kytyps5.android.ui.dp

/** Multi-line KEY=VALUE editor for the global debug switches; errors show under the field as you type. */
object DebugSwitchesDialog {
    fun show(activity: Activity, current: String, onSave: (String) -> Unit) {
        val errors = OptionRow.note(activity, "", Theme.DANGER)
        val field = EditText(activity).apply {
            setText(current)
            hint = "TU_DEBUG=sysmem\nMESA_VK_WSI_PRESENT_MODE=mailbox"
            setHintTextColor(Theme.TEXT_FAINT)
            setTextColor(Theme.TEXT)
            typeface = Theme.MONO
            textSize = Theme.TEXT_CAPTION + 1f
            minLines = LINES
            gravity = Gravity.TOP
            inputType = InputType.TYPE_CLASS_TEXT or InputType.TYPE_TEXT_FLAG_MULTI_LINE or
                InputType.TYPE_TEXT_FLAG_NO_SUGGESTIONS or InputType.TYPE_TEXT_FLAG_CAP_CHARACTERS
            background = Shapes.interactive(activity, Theme.INK, Theme.INK, Theme.RADIUS_S, Theme.LINE, Theme.BORDER)
            val pad = activity.dp(Theme.SPACE_M)
            setPadding(pad, pad, pad, pad)
        }
        field.addTextChangedListener(object : TextWatcher {
            override fun beforeTextChanged(s: CharSequence?, start: Int, count: Int, after: Int) = Unit
            override fun onTextChanged(s: CharSequence?, start: Int, before: Int, count: Int) = Unit
            override fun afterTextChanged(s: Editable?) {
                errors.text = DebugSwitches.parse(s.toString()).errors.joinToString("\n")
            }
        })
        val body = LinearLayout(activity).apply {
            orientation = LinearLayout.VERTICAL
            addView(Text.description(activity, "One KEY=VALUE per line, applied to every game the next time it starts. Names use A-Z, 0-9 and _. Lines starting with # are ignored."))
            addView(field, LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, LinearLayout.LayoutParams.WRAP_CONTENT).apply {
                topMargin = activity.dp(Theme.SPACE_M)
            })
            addView(errors, LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, LinearLayout.LayoutParams.WRAP_CONTENT).apply {
                topMargin = activity.dp(Theme.SPACE_S)
            })
        }
        ModalDialog(activity, "Debug switches")
            .content(body)
            .secondary("Cancel")
            .primary("Save") {
                val parsed = DebugSwitches.parse(field.text.toString())
                if (parsed.isValid) {
                    onSave(field.text.toString().trim())
                } else {
                    errors.text = parsed.errors.joinToString("\n")
                }
                parsed.isValid
            }
            .show()
    }

    private const val LINES = 6
}
