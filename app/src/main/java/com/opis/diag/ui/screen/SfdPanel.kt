package com.opis.diag.ui.screen

import android.content.Intent
import androidx.compose.foundation.layout.*
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.text.KeyboardOptions
import androidx.compose.foundation.text.selection.SelectionContainer
import androidx.compose.foundation.verticalScroll
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.rounded.*
import androidx.compose.material3.*
import androidx.compose.runtime.*
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.LocalClipboardManager
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.text.AnnotatedString
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.text.input.KeyboardType
import androidx.compose.ui.text.input.PasswordVisualTransformation
import androidx.compose.ui.unit.dp
import androidx.compose.ui.window.Dialog
import androidx.compose.ui.window.DialogProperties
import com.opis.diag.MainViewModel
import com.opis.diag.SfdService
import com.opis.diag.UiState
import com.opis.diag.ui.*
import com.opis.diag.ui.theme.Status

/**
 * Online authorization (VW "SFD") of the open unit. Newer units accept coding and some adaptations only after the
 * manufacturer's authorization service unlocked them. OPIS does the car side: it reads the unit's state, gets its
 * challenge and hands the unit the token. The token comes from the user's own account at that service, either
 * through an HTTPS service the user sets up or pasted in. OPIS never makes, keeps or changes a token.
 */
@Composable
fun SfdPanel(ui: UiState, vm: MainViewModel, connected: Boolean) {
    val st = ui.pvd
    LaunchedEffect(ui.unitIndex, connected) { if (st == null) vm.pvdRead() }
    if (st == null || !st.available || st.none) return          // a unit without online authorization: nothing to show
    var open by remember(ui.unitIndex) { mutableStateOf(false) }
    val protected = st.read && st.mode > 0
    val unlocked = protected && st.type > 0
    Panel {
        Row(verticalAlignment = Alignment.CenterVertically) {
            Text("Online authorization", style = MaterialTheme.typography.titleMedium, modifier = Modifier.weight(1f))
            when {
                !st.read -> Pill("Not read", Status.muted, Status.mutedBg)
                !protected -> Pill("Not needed", Status.good, Status.goodBg, Icons.Rounded.Check)
                unlocked -> Pill("Unlocked", Status.good, Status.goodBg, Icons.Rounded.LockOpen)
                else -> Pill("Locked", Status.warn, Status.warnBg, Icons.Rounded.Lock)
            }
        }
        Text(when {
            !st.read -> "Newer units accept coding only after the manufacturer's authorization service (SFD) unlocked them. " +
                "Check this unit when connected."
            !protected -> "This unit does not use online authorization: coding works as usual."
            unlocked -> "Unlocked: ${st.text.removePrefix("unlocked: ")}. Coding and adaptations can be written."
            else -> "This unit accepts coding only after an unlock from the manufacturer's authorization service, " +
                "with a token for your own account."
        }, style = MaterialTheme.typography.bodySmall, color = MaterialTheme.colorScheme.onSurfaceVariant)
        if (ui.pvdResult.isNotBlank() && !open) {
            Spacer(Modifier.height(6.dp))
            Text(ui.pvdResult, style = MaterialTheme.typography.bodyMedium, color = if (ui.pvdOk == true) Status.good else Status.bad)
        }
        Spacer(Modifier.height(10.dp))
        Row(horizontalArrangement = Arrangement.spacedBy(10.dp)) {
            SoftButton("Check", Icons.Rounded.Refresh, { vm.pvdRead() }, enabled = connected && !ui.busy)
            if (unlocked) SoftButton("End unlock", Icons.Rounded.Lock, { vm.pvdLock() }, enabled = connected && !ui.busy)
            else if (protected) SoftButton("Unlock…", Icons.Rounded.LockOpen, { open = true }, enabled = connected)
        }
    }
    if (open) SfdDialog(ui, vm, connected) { open = false }
}

@Composable
private fun SfdDialog(ui: UiState, vm: MainViewModel, connected: Boolean, onClose: () -> Unit) {
    val st = ui.pvd ?: return
    val clip = LocalClipboardManager.current
    val ctx = LocalContext.current
    val kinds = st.requests.ifEmpty { listOf(com.opis.diag.data.CodingChoice(2, "unlock request")) }
    var kind by remember { mutableStateOf(kinds.firstOrNull { it.label == "unlock request" }?.v?.toInt() ?: kinds.first().v.toInt()) }
    var kindsOpen by remember { mutableStateOf(false) }
    var token by remember { mutableStateOf("") }
    var svcOpen by remember { mutableStateOf(!ui.sfdService.set) }
    var url by remember { mutableStateOf(ui.sfdService.url) }
    var key by remember { mutableStateOf(ui.sfdService.key) }
    val unlocked = st.mode > 0 && st.type > 0
    LaunchedEffect(ui.pvdOk) { if (ui.pvdOk == true) token = "" }       // a token is used once: nothing kept
    Dialog(onDismissRequest = onClose, properties = DialogProperties(usePlatformDefaultWidth = false)) {
        Surface(Modifier.fillMaxSize(), color = MaterialTheme.colorScheme.background) {
            Column(Modifier.fillMaxSize()) {
                Row(Modifier.fillMaxWidth().padding(8.dp), verticalAlignment = Alignment.CenterVertically) {
                    IconButton(onClick = onClose) { Icon(Icons.Rounded.Close, "Close") }
                    Column(Modifier.weight(1f)) {
                        Text("Online authorization", style = MaterialTheme.typography.titleLarge)
                        Text(ui.modules.firstOrNull { it.index == ui.unitIndex }?.name ?: "", style = MaterialTheme.typography.bodyMedium,
                            color = MaterialTheme.colorScheme.onSurfaceVariant)
                    }
                }
                Column(Modifier.weight(1f).verticalScroll(rememberScrollState()).padding(16.dp), verticalArrangement = Arrangement.spacedBy(12.dp)) {
                    if (unlocked) Panel {
                        Text("Unlocked", style = MaterialTheme.typography.titleMedium, color = Status.good)
                        Text(st.text.removePrefix("unlocked: "), style = MaterialTheme.typography.bodyMedium)
                    }
                    // 1. the unit's challenge
                    Panel {
                        Text("1. The unit's challenge", style = MaterialTheme.typography.titleMedium)
                        Text("The unit makes a one-time challenge. Only a token the authorization service signed for exactly this " +
                            "challenge unlocks it.", style = MaterialTheme.typography.bodySmall, color = MaterialTheme.colorScheme.onSurfaceVariant)
                        Spacer(Modifier.height(8.dp))
                        Row(verticalAlignment = Alignment.CenterVertically) {
                            Text("Request: " + (kinds.firstOrNull { it.v.toInt() == kind }?.label ?: kind.toString()),
                                style = MaterialTheme.typography.bodyMedium, modifier = Modifier.weight(1f))
                            TextButton(onClick = { kindsOpen = true }) { Text("Change") }
                            DropdownMenu(kindsOpen, { kindsOpen = false }) {
                                kinds.forEach { c -> DropdownMenuItem({ Text(c.label) }, { kind = c.v.toInt(); kindsOpen = false }) }
                            }
                        }
                        SoftButton("Get challenge", Icons.Rounded.Key, { vm.pvdChallenge(kind) }, Modifier.fillMaxWidth(), enabled = connected && !ui.busy)
                        if (ui.pvdChallenge.isNotBlank()) {
                            Spacer(Modifier.height(8.dp))
                            Surface(shape = RoundedCornerShape(12.dp), color = MaterialTheme.colorScheme.surfaceVariant) {
                                SelectionContainer {
                                    Text(ui.pvdChallenge, Modifier.padding(12.dp), fontFamily = FontFamily.Monospace, style = MaterialTheme.typography.bodySmall)
                                }
                            }
                            Row(horizontalArrangement = Arrangement.spacedBy(10.dp)) {
                                TextButton(onClick = { clip.setText(AnnotatedString(ui.pvdChallenge)) }) { Icon(Icons.Rounded.ContentCopy, null); Spacer(Modifier.width(6.dp)); Text("Copy") }
                                TextButton(onClick = {
                                    ctx.startActivity(Intent.createChooser(Intent(Intent.ACTION_SEND).setType("application/json")
                                        .putExtra(Intent.EXTRA_TEXT, ui.pvdChallenge), "Send the challenge"))
                                }) { Icon(Icons.Rounded.IosShare, null); Spacer(Modifier.width(6.dp)); Text("Share") }
                            }
                        }
                    }
                    // 2. the token, from the user's own account
                    Panel {
                        Text("2. The token from your account", style = MaterialTheme.typography.titleMedium)
                        Text("The manufacturer's authorization service signs the token for your account (for example a GeKo / " +
                            "SFD workshop account). Send the challenge to it through your service below, or paste the token " +
                            "you received for this challenge.", style = MaterialTheme.typography.bodySmall, color = MaterialTheme.colorScheme.onSurfaceVariant)
                        Spacer(Modifier.height(8.dp))
                        if (ui.sfdService.set) {
                            BigButton("Send to my service", Icons.Rounded.CloudUpload, { vm.pvdFromService() },
                                enabled = connected && !ui.busy && ui.pvdChallenge.isNotBlank())
                            Text(java.net.URI(ui.sfdService.url).host ?: ui.sfdService.url, style = MaterialTheme.typography.bodySmall,
                                color = MaterialTheme.colorScheme.onSurfaceVariant, modifier = Modifier.padding(top = 4.dp))
                            Spacer(Modifier.height(8.dp))
                        }
                        OutlinedTextField(token, { t -> token = t.filter { it.isLetterOrDigit() || it.isWhitespace() } }, Modifier.fillMaxWidth(),
                            label = { Text("Token (hex)") }, shape = RoundedCornerShape(14.dp), minLines = 2, maxLines = 6,
                            textStyle = MaterialTheme.typography.bodySmall.copy(fontFamily = FontFamily.Monospace))
                        Row(horizontalArrangement = Arrangement.spacedBy(10.dp)) {
                            TextButton(onClick = { clip.getText()?.text?.let { token = it.trim() } }) { Icon(Icons.Rounded.ContentPaste, null); Spacer(Modifier.width(6.dp)); Text("Paste") }
                            Spacer(Modifier.weight(1f))
                            SoftButton("Hand to the unit", Icons.Rounded.LockOpen, { vm.pvdApply(token) },
                                enabled = connected && !ui.busy && token.count { it.isLetterOrDigit() } >= 2)
                        }
                        if (ui.pvdResult.isNotBlank()) {
                            Text(ui.pvdResult, style = MaterialTheme.typography.bodyLarge, color = if (ui.pvdOk == true) Status.good else Status.bad)
                        }
                    }
                    // the user's own authorization service
                    Panel {
                        Row(verticalAlignment = Alignment.CenterVertically) {
                            Column(Modifier.weight(1f)) {
                                Text("My authorization service", style = MaterialTheme.typography.titleMedium)
                                Text(if (ui.sfdService.set) "Set" else "Not set", style = MaterialTheme.typography.bodySmall,
                                    color = MaterialTheme.colorScheme.onSurfaceVariant)
                            }
                            TextButton(onClick = { svcOpen = !svcOpen }) { Text(if (svcOpen) "Hide" else "Edit") }
                        }
                        if (svcOpen) {
                            Text("An HTTPS address that takes the challenge (JSON, as shown above) and answers {\"token\": \"<hex>\"}, " +
                                "signed for your account. OPIS sends the challenge only there, only when you tap Send, and does not keep tokens.",
                                style = MaterialTheme.typography.bodySmall, color = MaterialTheme.colorScheme.onSurfaceVariant)
                            Spacer(Modifier.height(8.dp))
                            OutlinedTextField(url, { url = it.trim() }, Modifier.fillMaxWidth(), singleLine = true, label = { Text("https://…") },
                                shape = RoundedCornerShape(14.dp), keyboardOptions = KeyboardOptions(keyboardType = KeyboardType.Uri),
                                isError = url.isNotEmpty() && !url.startsWith("https://"))
                            Spacer(Modifier.height(8.dp))
                            OutlinedTextField(key, { key = it.trim() }, Modifier.fillMaxWidth(), singleLine = true, label = { Text("Access key (optional)") },
                                shape = RoundedCornerShape(14.dp), visualTransformation = PasswordVisualTransformation())
                            Spacer(Modifier.height(8.dp))
                            Row(horizontalArrangement = Arrangement.spacedBy(10.dp)) {
                                SoftButton("Save", Icons.Rounded.Check, { vm.setSfdService(SfdService(url, key)); svcOpen = false },
                                    enabled = url.isEmpty() || url.startsWith("https://"))
                                if (ui.sfdService.url.isNotEmpty()) TextButton(onClick = { url = ""; key = ""; vm.setSfdService(SfdService()) }) { Text("Remove") }
                            }
                        }
                    }
                }
            }
        }
    }
}
