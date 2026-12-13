package com.opis.diag.ui.screen

import androidx.compose.foundation.layout.*
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.items
import androidx.compose.foundation.lazy.rememberLazyListState
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.rounded.IosShare
import androidx.compose.material3.*
import androidx.compose.runtime.*
import androidx.compose.ui.Modifier
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.unit.dp
import com.opis.diag.UiState
import com.opis.diag.ui.TopBar
import com.opis.diag.ui.theme.Status

/** Everything the session said, newest at the bottom. */
@Composable
fun LogScreen(ui: UiState, onBack: () -> Unit, onShareLogs: () -> Unit) {
    val state = rememberLazyListState()
    LaunchedEffect(ui.log.size) { if (ui.log.isNotEmpty()) state.scrollToItem(ui.log.size - 1) }
    Column(Modifier.fillMaxSize()) {
        TopBar("Session log", if (ui.recording) "Recording this session" else null, onBack) {
            IconButton(onClick = onShareLogs) { Icon(Icons.Rounded.IosShare, "Share logs") }
        }
        LazyColumn(state = state, modifier = Modifier.fillMaxSize(), contentPadding = PaddingValues(horizontal = 16.dp, vertical = 8.dp)) {
            items(ui.log) { line ->
                Text(line, fontFamily = FontFamily.Monospace, style = MaterialTheme.typography.bodySmall, modifier = Modifier.padding(vertical = 1.dp),
                    color = when {
                        line.contains("[OK]") || line.contains("[UNLOCKED]") || line.contains("[DONE]") -> Status.good
                        line.contains("[ERROR]") || line.contains("[FAIL") || line.contains("[LOCKED]") -> Status.bad
                        line.startsWith("[") -> Status.warn
                        else -> MaterialTheme.colorScheme.onSurface
                    })
            }
        }
    }
}
