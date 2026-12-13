package com.opis.diag.ui.screen

import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.*
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.rounded.*
import androidx.compose.material3.*
import androidx.compose.runtime.Composable
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.alpha
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.vector.ImageVector
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.opis.diag.Link
import com.opis.diag.UiState
import com.opis.diag.data.UnitScan
import com.opis.diag.ui.*
import com.opis.diag.ui.theme.Status

@Composable
fun HomeScreen(
    ui: UiState,
    onConnection: () -> Unit, onCheck: () -> Unit, onOpenCheck: () -> Unit,
    onUnit: (Int, UnitTab?) -> Unit, onService: () -> Unit, onPickVehicle: () -> Unit, onMore: () -> Unit, onImport: () -> Unit,
    onReadCar: () -> Unit = {}, onDemo: () -> Unit = {}, onObd: () -> Unit = {}, onBackups: () -> Unit = {},
) {
    val v = ui.vehicle
    LazyColumn(Modifier.fillMaxSize(), contentPadding = PaddingValues(start = 16.dp, end = 16.dp, top = 8.dp, bottom = 32.dp),
        verticalArrangement = Arrangement.spacedBy(14.dp)) {
        item {
            Row(Modifier.fillMaxWidth().padding(start = 4.dp), verticalAlignment = Alignment.CenterVertically) {
                Column(Modifier.weight(1f)) {
                    com.opis.diag.ui.OpisLogo(size = 28.sp)
                }
                ConnectionPill(ui, onConnection)
                IconButton(onClick = onMore) { Icon(Icons.Rounded.MoreVert, "More") }
            }
        }
        when {
            !ui.dataReady -> item {
                Panel {
                    EmptyState(Icons.Rounded.FolderOpen, "Add your vehicle data",
                        "OPIS ships no vehicle data. Build it once on a computer from your own licensed diagnostic installation " +
                            "(tools/packs), then import that folder here. Or try the demo car first.") {
                        Column(verticalArrangement = Arrangement.spacedBy(10.dp)) {
                            BigButton("Import data folder", Icons.Rounded.FolderOpen, onImport)
                            SoftButton("Try the demo car", Icons.Rounded.DirectionsCar, onDemo, Modifier.fillMaxWidth(), enabled = !ui.busy)
                        }
                    }
                }
            }
            v == null -> item {
                Panel {
                    val reading = ui.busy && ui.status.startsWith("Reading")
                    EmptyState(if (ui.noCar) Icons.Rounded.PowerOff else Icons.Rounded.DirectionsCar,
                        if (ui.noCar) "The adapter sees no car" else "Which car is it?",
                        if (ui.noCar) "${ui.adapterName.ifBlank { "The adapter" }} answers, but there is no car on its diagnostic socket. " +
                            "Plug it into the car, turn the ignition on (engine off), then read the car."
                        else "Connect the adapter and OPIS reads the car from its VIN — or pick the model line.") {
                        Column(verticalArrangement = Arrangement.spacedBy(10.dp)) {
                            if (ui.link == Link.None) BigButton("Connect adapter", Icons.Rounded.Usb, onConnection, enabled = !ui.busy)
                            else BigButton(if (reading) "Reading the VIN…" else "Read the car", Icons.Rounded.Refresh, onReadCar, enabled = !ui.busy)
                            SoftButton("Choose from the list", Icons.Rounded.Search, onPickVehicle, Modifier.fillMaxWidth())
                        }
                    }
                }
            }
            else -> {
                item { VehicleCard(ui, onPickVehicle) }
                if (ui.link == Link.None) item { ConnectHint(onConnection) }
                item {
                    val checking = ui.busy && ui.status.startsWith("Checking")
                    BigButton(if (checking) "Checking every unit…" else if (ui.scanAt > 0) "Check again" else "Check car",
                        Icons.Rounded.HealthAndSafety, onCheck, enabled = !ui.busy && ui.link != Link.None)
                    if (checking) { Spacer(Modifier.height(8.dp)); LinearProgressIndicator(Modifier.fillMaxWidth().height(4.dp).clip(RoundedCornerShape(2.dp))) }
                }
                if (ui.scanAt > 0) item { LastCheckCard(ui.scan.values.toList(), ui.scanAt, onOpenCheck) }
                item {
                    val liveIdx = ui.modules.sortedBy { Names.system(it.name).rank }.firstOrNull { it.live > 0 }?.index ?: -1
                    Row(horizontalArrangement = Arrangement.spacedBy(12.dp)) {
                        QuickTile(Icons.Rounded.Speed, "Live data", "Watch values move", Modifier.weight(1f), enabled = liveIdx >= 0) {
                            onUnit(liveIdx, UnitTab.Live)
                        }
                        QuickTile(Icons.Rounded.Handyman, "Service", "${ui.jobs.size} guided jobs", Modifier.weight(1f), enabled = ui.jobs.isNotEmpty(),
                            onClick = onService)
                    }
                }
                item {
                    Row(horizontalArrangement = Arrangement.spacedBy(12.dp)) {
                        QuickTile(Icons.Rounded.Co2, "Emissions", ui.obd?.firstOrNull()?.let { e ->
                            if (e.mil) "Warning lamp ON" else "${e.monitors.count { it.complete }} of ${e.monitors.size} ready" } ?: "OBD readiness and codes",
                            Modifier.weight(1f), enabled = ui.link != Link.None, onClick = onObd)
                        QuickTile(Icons.Rounded.Backup, "Backups", "Coding of every unit", Modifier.weight(1f), onClick = onBackups)
                    }
                }
                if (ui.modules.isNotEmpty()) {
                    item { SectionLabel("Control units in this car") }
                    item {
                        Panel(padding = 0.dp) {
                            Spacer(Modifier.height(6.dp))
                            ui.modules.sortedWith(compareBy({ if (it.addr >= 0) it.addr else 0x1000 + Names.system(it.name).rank }, { it.name })).forEach { m ->
                                val s = Names.system(m.name)
                                val scan = ui.scan[m.index]
                                ListRow(s.icon, Names.withAddress(s.name, m.addr), s.hint, onClick = { onUnit(m.index, null) },
                                    trailing = {
                                        if (ui.scanAt > 0) ScanPill(scan)
                                        else Icon(Icons.Rounded.ChevronRight, null, tint = MaterialTheme.colorScheme.onSurfaceVariant)
                                    })
                            }
                            Spacer(Modifier.height(6.dp))
                        }
                    }
                }
            }
        }
    }
}

/** "Golf 7 2013-2020" -> "Golf 7" and "2013–2020". */
fun splitTitle(t: String): Pair<String, String> {
    val m = Regex("""^(.*?)\s+((?:19|20)\d\d\s*[-–]\s*(?:(?:19|20)\d\d|today|now)?|(?:19|20)\d\d\+?|since (?:19|20)\d\d)$""").matchEntire(t.trim())
        ?: return t.trim() to ""
    return m.groupValues[1].trim() to m.groupValues[2].replace("-", "–").replace(" ", "")
}

@Composable
private fun VehicleCard(ui: UiState, onPick: () -> Unit) {
    val v = ui.vehicle ?: return
    val (model, years) = splitTitle(v.title.ifBlank { "Vehicle" })
    Panel(onClick = onPick) {
        Row(verticalAlignment = Alignment.CenterVertically) {
            IconBadge(Icons.Rounded.DirectionsCar, size = 60.dp)
            Spacer(Modifier.width(16.dp))
            Column(Modifier.weight(1f)) {
                Text(model, style = MaterialTheme.typography.headlineSmall, maxLines = 2, overflow = TextOverflow.Ellipsis)
                Text(listOfNotNull(years.takeIf { it.isNotBlank() }, v.packId.takeIf { it.isNotBlank() }).joinToString(" · "),
                    style = MaterialTheme.typography.bodyMedium, color = MaterialTheme.colorScheme.onSurfaceVariant)
                if (v.vin.isNotBlank()) Text("VIN ${v.vin}", style = MaterialTheme.typography.bodySmall, color = MaterialTheme.colorScheme.onSurfaceVariant)
            }
            Text("Change", style = MaterialTheme.typography.labelLarge, color = MaterialTheme.colorScheme.primary)
        }
    }
}

@Composable
private fun ConnectHint(onConnection: () -> Unit) {
    Surface(shape = RoundedCornerShape(18.dp), color = Status.warnBg, modifier = Modifier.fillMaxWidth().clickable(onClick = onConnection)) {
        Row(Modifier.padding(horizontal = 16.dp, vertical = 14.dp), verticalAlignment = Alignment.CenterVertically) {
            Icon(Icons.Rounded.UsbOff, null, tint = Status.warn)
            Spacer(Modifier.width(12.dp))
            Column(Modifier.weight(1f)) {
                Text("Adapter not connected", style = MaterialTheme.typography.titleSmall, color = MaterialTheme.colorScheme.onSurface)
                Text("Plug it in and turn the ignition on", style = MaterialTheme.typography.bodyMedium, color = MaterialTheme.colorScheme.onSurfaceVariant)
            }
            Text("Connect", style = MaterialTheme.typography.labelLarge, color = Status.warn)
        }
    }
}

@Composable
private fun LastCheckCard(scan: List<UnitScan>, at: Long, onOpen: () -> Unit) {
    val problems = scan.sumOf { it.faults.size }
    val units = scan.count { it.faults.isNotEmpty() }
    val now = scan.any { u -> u.faults.any { it.sev >= 2 } }
    val (fg, bg) = when { problems == 0 -> Status.good to Status.goodBg; now -> Status.bad to Status.badBg; else -> Status.warn to Status.warnBg }
    Panel(onClick = onOpen) {
        Row(verticalAlignment = Alignment.CenterVertically) {
            IconBadge(if (problems == 0) Icons.Rounded.CheckCircle else Icons.Rounded.Warning, fg, bg, 48.dp)
            Spacer(Modifier.width(14.dp))
            Column(Modifier.weight(1f)) {
                Text(if (problems == 0) "No problems found" else "$problems problem${if (problems == 1) "" else "s"} in $units unit${if (units == 1) "" else "s"}",
                    style = MaterialTheme.typography.titleMedium)
                Text("${scan.count { it.present }} units answered · ${ago(at)}", style = MaterialTheme.typography.bodyMedium, color = MaterialTheme.colorScheme.onSurfaceVariant)
            }
            Icon(Icons.Rounded.ChevronRight, null, tint = MaterialTheme.colorScheme.onSurfaceVariant)
        }
    }
}

@Composable
private fun QuickTile(icon: ImageVector, title: String, text: String, modifier: Modifier, enabled: Boolean = true, onClick: () -> Unit) {
    Surface(onClick = onClick, enabled = enabled, modifier = modifier, shape = CardShape, color = MaterialTheme.colorScheme.surface, shadowElevation = 1.dp) {
        Column(Modifier.padding(16.dp).alpha(if (enabled) 1f else 0.4f)) {
            IconBadge(icon, size = 44.dp)
            Spacer(Modifier.height(12.dp))
            Text(title, style = MaterialTheme.typography.titleMedium)
            Text(text, style = MaterialTheme.typography.bodyMedium, color = MaterialTheme.colorScheme.onSurfaceVariant, maxLines = 1, overflow = TextOverflow.Ellipsis)
        }
    }
}

/** Status of one unit after a check. */
@Composable
fun ScanPill(s: UnitScan?) = when {
    s != null && s.missing -> Pill("No answer", Status.bad, Status.badBg)
    s == null || !s.present -> Pill("Not found", Status.muted, Status.mutedBg)
    s.faults.isEmpty() && s.note.isNotBlank() -> Pill("Not read", Status.warn, Status.warnBg)
    s.faults.isEmpty() -> Pill("OK", Status.good, Status.goodBg, Icons.Rounded.Check)
    else -> {
        val (fg, bg) = if (s.faults.any { it.sev >= 2 }) Status.bad to Status.badBg else Status.warn to Status.warnBg
        Pill("${s.faults.size} problem${if (s.faults.size == 1) "" else "s"}", fg, bg)
    }
}

/** The small "Connected / Not connected / Demo" pill at the top. */
@Composable
fun ConnectionPill(ui: UiState, onClick: () -> Unit) {
    val (text, fg, bg) = when (ui.link) {
        Link.Adapter -> Triple("Connected", Status.good, Status.goodBg)
        Link.Demo -> Triple("Demo mode", MaterialTheme.colorScheme.primary, MaterialTheme.colorScheme.primaryContainer)
        Link.Replay -> Triple("Playback", MaterialTheme.colorScheme.primary, MaterialTheme.colorScheme.primaryContainer)
        Link.None -> Triple(if (ui.connecting) "Connecting…" else "Not connected", Status.muted, Status.mutedBg)
    }
    Row(Modifier.clip(RoundedCornerShape(50)).background(bg).clickable(onClick = onClick).padding(horizontal = 12.dp, vertical = 7.dp),
        verticalAlignment = Alignment.CenterVertically) {
        Box(Modifier.size(9.dp).clip(CircleShape).background(fg))
        Spacer(Modifier.width(7.dp))
        Text(text, style = MaterialTheme.typography.labelMedium, color = fg)
    }
}

fun ago(t: Long): String {
    val s = (System.currentTimeMillis() - t) / 1000
    return when {
        s < 60 -> "just now"
        s < 3600 -> "${s / 60} min ago"
        s < 86400 -> "${s / 3600} h ago"
        else -> "${s / 86400} days ago"
    }
}
