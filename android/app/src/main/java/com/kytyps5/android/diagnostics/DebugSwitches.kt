package com.kytyps5.android.diagnostics

import com.kytyps5.android.library.EnvVar
import com.kytyps5.android.library.EnvVars

/**
 * "Debug switches": global KEY=VALUE environment variables (TU_DEBUG, MESA_*, KYTY_* ...) applied at
 * the next game start through the same path as per-game variables (GameEnvironment). Names are
 * stricter than per-game variables: upper-case letters, digits and underscores only.
 */
object DebugSwitches {
    private val KEY = Regex("^[A-Z_][A-Z0-9_]*$")

    /** [errors] are one line each, prefixed with the line number, ready to show beside the editor. */
    data class Parsed(val vars: List<EnvVar>, val errors: List<String>) {
        val isValid: Boolean get() = errors.isEmpty()
    }

    fun parse(text: String): Parsed {
        val vars = LinkedHashMap<String, EnvVar>()
        val errors = mutableListOf<String>()
        text.lines().forEachIndexed { index, raw ->
            val line = raw.trim()
            if (line.isEmpty() || line.startsWith("#")) return@forEachIndexed
            val problem = lineProblem(line)
            if (problem != null) {
                errors += "Line ${index + 1}: $problem"
                return@forEachIndexed
            }
            val key = line.substringBefore('=').trim()
            vars.remove(key)
            vars[key] = EnvVar(key, line.substringAfter('=').trim())
        }
        return Parsed(vars.values.toList(), errors)
    }

    private fun lineProblem(line: String): String? {
        val eq = line.indexOf('=')
        if (eq < 0) return "expected KEY=VALUE"
        val key = line.substring(0, eq).trim()
        return when {
            key.isEmpty() -> "the name before = is empty"
            !KEY.matches(key) -> "\"$key\" is not a valid name (use A-Z, 0-9 and _, not starting with a digit)"
            EnvVars.isBlocked(key) -> "$key cannot be changed from here"
            else -> null
        }
    }

    /** Debug switches first, then per-game variables, which win on a clash. */
    fun merge(global: List<EnvVar>, perGame: List<EnvVar>): List<EnvVar> {
        val overridden = perGame.map { it.key }.toSet()
        return global.filter { it.key !in overridden } + perGame
    }
}
