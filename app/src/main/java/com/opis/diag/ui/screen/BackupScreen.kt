package com.opis.diag.ui.screen

import androidx.activity.compose.BackHandler
import androidx.compose.foundation.layout.*
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.items
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.rounded.*
import androidx.compose.material3.*
import androidx.compose.runtime.*
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import com.opis.diag.Link
import com.opis.diag.MainViewModel
import com.opis.diag.UiState
import com.opis.diag.data.Backup
import com.opis.diag.data.BackupCoding
import com.opis.diag.data.BackupUnit
import com.opis.diag.ui.*
import com.opis.diag.ui.theme.Status
import java.text.DateFormat
import java.util.Date

/** Coding backups: save every editable coding of the car before changing anything, see what changed since, put it back. */
@Composable
fun BackupScreen(ui: UiState, vm: MainViewModel, onBack: () -> Unit, onConnect: () -> Unit, onShare: (Backup) -> Unit) {
    LaunchedEffect(Unit) { vm.loadBackups() }
    var open by remember { mutableStateOf<Backup?>(null) }
    var restore by remember { mutableStateOf<Pair<BackupUnit, BackupCoding>?>(null) }
    var delete by remember { mutableStateOf<Backup?>(null) }
    var onlyChanged by remember { mutableStateOf(true) }
    val b = open?.let { o -> ui.backups.firstOrNull { it.file == o.file } }
    val vin = ui.vehicle?.vin.orEmpty()
    BackHandler(enabled = b != null) { open = null }
    Column(Modifier.fillMaxSize()) {
        TopBar(if (b == null) "Coding backups" else "Backup", b?.let { DateFormat.getDateTimeInstance(DateFormat.MEDIUM, DateFormat.SHORT).format(Date(it.at)) }
            ?: ui.vehicle?.title, onBack = { if (b != null) open = null else onBack() }) {
            if (b != null) IconButton(onClick = { onShare(b) }) { Icon(Icons.Rounded.IosShare, "Share") }
        }
        LazyColumn(contentPadding = PaddingValues(16.dp), verticalArrangement = Arrangement.spacedBy(12.dp)) {
            if (ui.running != null && (ui.running == "Coding backup" || ui.running.startsWith("Coding back"))) item { RunCard(ui, vm) }
            if (b == null) {
                item {
                    Text("A backup keeps the coding of every unit that answers, exactly as read. Make one before changing anything: " +
                        "later you see what changed since and can put any coding back.",
                        style = MaterialTheme.typography.bodyMedium, color = MaterialTheme.colorScheme.onSurfaceVariant)
                }
                item {
                    if (ui.link == Link.None) BigButton("Connect adapter", Icons.Rounded.Usb, onConnect)
                    else BigButton(if (ui.busy && ui.status.startsWith("Backing")) "Reading every coding…" else "Back up the coding now",
                        Icons.Rounded.Backup, vm::backupNow, enabled = !ui.busy)
                    if (ui.scanAt == 0L && ui.link != Link.None) Text("Tip: check the car first - then only the units that answer are read.",
                        style = MaterialTheme.typography.bodySmall, color = MaterialTheme.colorScheme.onSurfaceVariant, modifier = Modifier.padding(top = 6.dp))
                }
                if (ui.backups.isEmpty()) item { EmptyState(Icons.Rounded.Inventory2, "No backups yet", "Backups are kept on the phone and can be shared.") }
                else {
                    item { SectionLabel("Saved") }
                    item {
                        Panel(padding = 0.dp) {
                            ui.backups.forEach { k ->
                                val thisCar = vin.isNotBlank() && k.vin == vin
                                ListRow(Icons.Rounded.Inventory2, DateFormat.getDateTimeInstance(DateFormat.MEDIUM, DateFormat.SHORT).format(Date(k.at)),
                                    listOf(k.vin.ifBlank { null }, k.pack.ifBlank { null }, "${k.units.size} units, ${k.count} codings",
                                        if (thisCar) "this car" else null).filterNotNull().joinToString(" · "),
                                    onClick = { open = k; vm.loadBackups() },
                                    trailing = { IconButton(onClick = { delete = k }) { Icon(Icons.Rounded.DeleteOutline, "Delete") } })
                            }
                        }
                    }
                }
            } else {
                val other = vin.isNotBlank() && b.vin.isNotBlank() && b.vin != vin
                item {
                    Panel {
                        Text(listOf(b.vin, b.pack).filter { it.isNotBlank() }.joinToString(" · "), style = MaterialTheme.typography.titleMedium)
                        Text("${b.units.size} units, ${b.count} codings", style = MaterialTheme.typography.bodyMedium, color = MaterialTheme.colorScheme.onSurfaceVariant)
                        if (other) Text("This backup is of another car (VIN ${b.vin}). Do not put it back into this one.",
                            color = Status.bad, style = MaterialTheme.typography.bodyMedium, modifier = Modifier.padding(top = 6.dp))
                        Spacer(Modifier.height(10.dp))
                        if (ui.link == Link.None) SoftButton("Connect adapter", Icons.Rounded.Usb, onConnect, Modifier.fillMaxWidth())
                        else SoftButton(if (ui.busy && ui.status.startsWith("Comparing")) "Comparing…" else "Compare with the car", Icons.Rounded.CompareArrows,
                            { vm.compareBackup(b) }, Modifier.fillMaxWidth(), enabled = !ui.busy)
                        val cmp = b.units.flatMap { u -> u.codings.mapNotNull { ui.backupCompare["${u.module}|${it.name}"] } }
                        if (cmp.isNotEmpty()) Text("${cmp.count { it.result == 0 }} the same · ${cmp.count { it.result == 1 }} changed since" +
                            (cmp.count { it.result < 0 }.takeIf { it > 0 }?.let { " · $it not read" } ?: ""),
                            style = MaterialTheme.typography.bodyMedium, modifier = Modifier.padding(top = 8.dp))
                        if (cmp.isNotEmpty()) FilterChip(selected = onlyChanged, onClick = { onlyChanged = !onlyChanged },
                            label = { Text("Only what is not the same") }, modifier = Modifier.padding(top = 6.dp))
                    }
                }
                val compared = b.units.any { u -> u.codings.any { ui.backupCompare.containsKey("${u.module}|${it.name}") } }
                if (compared && onlyChanged && b.units.all { u -> u.codings.all { (ui.backupCompare["${u.module}|${it.name}"]?.result ?: 0) == 0 } } && !ui.busy)
                    item { EmptyState(Icons.Rounded.CheckCircle, "As in the backup", "Every coding of the backup is the same in the car.") }
                b.units.forEach { u ->
                    val shown = if (compared && onlyChanged) u.codings.filter { (ui.backupCompare["${u.module}|${it.name}"]?.result ?: 0) != 0 } else u.codings
                    if (shown.isEmpty()) return@forEach
                    item { SectionLabel(Names.withAddress(Names.system(u.module).name, u.addr)) }
                    item {
                        Panel(padding = 0.dp) {
                            shown.forEach { c ->
                                val r = ui.backupCompare["${u.module}|${c.name}"]
                                Column(Modifier.fillMaxWidth().padding(horizontal = 18.dp, vertical = 10.dp)) {
                                    Row(verticalAlignment = Alignment.CenterVertically) {
                                        Column(Modifier.weight(1f)) {
                                            Text(c.name, style = MaterialTheme.typography.titleSmall)
                                            Text(c.raw, style = MaterialTheme.typography.bodySmall, maxLines = 1, overflow = TextOverflow.Ellipsis,
                                                color = MaterialTheme.colorScheme.onSurfaceVariant)
                                        }
                                        when (r?.result) {
                                            0 -> Pill("Same", Status.good, Status.goodBg)
                                            1 -> Pill("Changed", Status.warn, Status.warnBg)
                                            -1 -> Pill("Not read", Status.bad, Status.badBg)
                                            else -> {}
                                        }
                                    }
                                    if (r?.result == 1) {
                                        r.diff.take(12).forEach { Text("• " + Names.pretty(it.substringBefore(": ")) + ": now " + it.substringAfter(": ").replace("  ->  ", " · backup "),
                                            style = MaterialTheme.typography.bodySmall) }
                                        if (r.diff.size > 12) Text("… and ${r.diff.size - 12} more", style = MaterialTheme.typography.bodySmall)
                                        if (!other) TextButton(onClick = { restore = u to c }, enabled = !ui.busy && ui.link != Link.None) {
                                            Icon(Icons.Rounded.Restore, null); Spacer(Modifier.width(6.dp)); Text("Put the backup back")
                                        }
                                    }
                                }
                                HorizontalDivider(Modifier.padding(horizontal = 18.dp))
                            }
                        }
                    }
                }
            }
        }
    }
    restore?.let { (u, c) ->
        ConfirmDialog("Put the coding back?", "${Names.system(u.module).name}: \"${c.name}\" is written as the backup has it. " +
            "The unit may need the ignition off and on afterwards.", "Write", onConfirm = { vm.restoreBackup(u, c); restore = null },
            onDismiss = { restore = null }, icon = Icons.Rounded.Restore)
    }
    delete?.let { k ->
        ConfirmDialog("Delete this backup?", "The file is removed from the phone.", "Delete",
            onConfirm = { vm.deleteBackup(k); delete = null; if (open?.file == k.file) open = null }, onDismiss = { delete = null }, icon = Icons.Rounded.DeleteOutline)
    }
}
