package com.opis.diag.ui.theme

import androidx.compose.runtime.Immutable
import androidx.compose.runtime.staticCompositionLocalOf
import androidx.compose.ui.graphics.Color

/** Status colours used across the app: green = fine, amber = look at it, red = needs attention. */
@Immutable
data class StatusColors(
    val good: Color, val goodBg: Color,
    val warn: Color, val warnBg: Color,
    val bad: Color, val badBg: Color,
    val muted: Color, val mutedBg: Color,
)

val LightStatus = StatusColors(
    good = Color(0xFF15803D), goodBg = Color(0xFFDCFCE7),
    warn = Color(0xFFB45309), warnBg = Color(0xFFFEF3C7),
    bad = Color(0xFFDC2626), badBg = Color(0xFFFEE2E2),
    muted = Color(0xFF6B7280), mutedBg = Color(0xFFF1F3F6),
)

val DarkStatus = StatusColors(
    good = Color(0xFF4ADE80), goodBg = Color(0xFF12301F),
    warn = Color(0xFFFBBF24), warnBg = Color(0xFF3A2C0B),
    bad = Color(0xFFF87171), badBg = Color(0xFF3D1616),
    muted = Color(0xFF9AA3B2), mutedBg = Color(0xFF222731),
)

val LocalStatus = staticCompositionLocalOf { LightStatus }

/** Colours of the live-data graphs. */
val SeriesColors = listOf(
    Color(0xFF3B82F6), Color(0xFF10B981), Color(0xFFF59E0B), Color(0xFFEF4444),
    Color(0xFF8B5CF6), Color(0xFF06B6D4), Color(0xFFEC4899), Color(0xFF84CC16),
)
