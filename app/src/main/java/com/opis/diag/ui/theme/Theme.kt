package com.opis.diag.ui.theme

import androidx.compose.foundation.isSystemInDarkTheme
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.darkColorScheme
import androidx.compose.material3.lightColorScheme
import androidx.compose.runtime.Composable
import androidx.compose.runtime.CompositionLocalProvider
import androidx.compose.runtime.ReadOnlyComposable
import androidx.compose.ui.graphics.Color

private val Light = lightColorScheme(
    primary = Color(0xFF2563EB), onPrimary = Color.White,
    primaryContainer = Color(0xFFDBE7FF), onPrimaryContainer = Color(0xFF0B3A9E),
    secondary = Color(0xFF475569), onSecondary = Color.White,
    secondaryContainer = Color(0xFFE4ECFD), onSecondaryContainer = Color(0xFF173A8C),
    background = Color(0xFFF5F6F8), onBackground = Color(0xFF14171C),
    surface = Color(0xFFFFFFFF), onSurface = Color(0xFF14171C),
    surfaceVariant = Color(0xFFEEF0F4), onSurfaceVariant = Color(0xFF5E6673),
    surfaceContainerLow = Color(0xFFFFFFFF), surfaceContainer = Color(0xFFF7F8FA),
    surfaceContainerHigh = Color(0xFFFFFFFF), surfaceContainerHighest = Color(0xFFEEF0F4),
    outline = Color(0xFFD5D9E0), outlineVariant = Color(0xFFE6E9EE),
    error = Color(0xFFDC2626), onError = Color.White,
)

private val Dark = darkColorScheme(
    primary = Color(0xFF7AA7FF), onPrimary = Color(0xFF0A1F4D),
    primaryContainer = Color(0xFF1C3264), onPrimaryContainer = Color(0xFFD6E3FF),
    secondary = Color(0xFFA9B4C6), onSecondary = Color(0xFF111418),
    secondaryContainer = Color(0xFF243352), onSecondaryContainer = Color(0xFFD6E3FF),
    background = Color(0xFF0F1115), onBackground = Color(0xFFEEF1F5),
    surface = Color(0xFF181B21), onSurface = Color(0xFFEEF1F5),
    surfaceVariant = Color(0xFF22262E), onSurfaceVariant = Color(0xFF9AA3B2),
    surfaceContainerLow = Color(0xFF181B21), surfaceContainer = Color(0xFF1C2027),
    surfaceContainerHigh = Color(0xFF22262E), surfaceContainerHighest = Color(0xFF2A2F38),
    outline = Color(0xFF353B46), outlineVariant = Color(0xFF2A2F38),
    error = Color(0xFFF87171), onError = Color(0xFF2B0A0A),
)

@Composable
fun OpisTheme(dark: Boolean = isSystemInDarkTheme(), content: @Composable () -> Unit) {
    CompositionLocalProvider(LocalStatus provides if (dark) DarkStatus else LightStatus) {
        MaterialTheme(colorScheme = if (dark) Dark else Light, typography = OpisType, content = content)
    }
}

/** Shortcut: `Status.good`, `Status.bad`, … */
val Status: StatusColors @Composable @ReadOnlyComposable get() = LocalStatus.current
