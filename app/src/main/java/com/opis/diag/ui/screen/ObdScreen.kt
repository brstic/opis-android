package com.opis.diag.ui.screen

import androidx.compose.foundation.layout.*
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.rounded.*
import androidx.compose.material3.*
import androidx.compose.runtime.*
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.unit.dp
import com.opis.diag.Link
import com.opis.diag.MainViewModel
import com.opis.diag.UiState
import com.opis.diag.data.ObdCode
import com.opis.diag.data.ObdEcu
import com.opis.diag.ui.*
import com.opis.diag.ui.theme.Status

/** Generic OBD-II (the emissions standard every car has): warning lamp, readiness, emission codes, freeze frame,
 *  calibration ids and the standard live values. What an emissions inspection looks at. */
@Composable
fun ObdScreen(ui: UiState, vm: MainViewModel, onBack: () -> Unit, onConnect: () -> Unit) {
    LaunchedEffect(ui.link) { if (ui.link != Link.None && ui.obd == null && !ui.busy) vm.obdRead() }
    DisposableEffect(Unit) { onDispose { vm.obdStop() } }
    var clear by remember { mutableStateOf(false) }
    var chosen by remember { mutableStateOf(setOf<Int>()) }
    Column(Modifier.fillMaxSize()) {
        TopBar("Emissions (OBD)", ui.vehicle?.title, onBack) {
            if (ui.link != Link.None) IconButton(onClick = vm::obdRead, enabled = !ui.busy) { Icon(Icons.Rounded.Refresh, "Read again") }
        }
        if (ui.link == Link.None) { EmptyState(Icons.Rounded.UsbOff, "Connect the adapter",
            "OBD reads the emission units of the car. Plug in the adapter, turn the ignition on, then connect.") { BigButton("Connect", Icons.Rounded.Usb, onConnect) }
            return@Column }
        val es = ui.obd
        if (es == null) { Loading("Reading the emission units…"); return@Column }
        val liveEcu = es.firstOrNull { it.pids.isNotEmpty() }
        val sel = chosen.ifEmpty { liveEcu?.pids?.take(8)?.map { it.id }?.toSet() ?: emptySet() }
        LazyColumn(Modifier.weight(1f), contentPadding = PaddingValues(16.dp), verticalArrangement = Arrangement.spacedBy(12.dp)) {
            if (es.isEmpty()) { item { EmptyState(Icons.Rounded.CloudOff, "No OBD answer",
                "No unit answered the generic OBD requests. Turn the ignition on; very old cars use OBD over K-line, which OPIS reads through the units' own diagnosis.") }
                return@LazyColumn }
            val mil = es.any { it.mil }
            val codes = es.sumOf { it.stored.size + it.pending.size + it.permanent.size }
            val notReady = es.flatMap { it.monitors }.count { !it.complete }
            item {
                Panel {
                    Row(verticalAlignment = Alignment.CenterVertically) {
                        IconBadge(if (mil) Icons.Rounded.Warning else Icons.Rounded.CheckCircle,
                            tint = if (mil) Status.bad else Status.good, bg = if (mil) Status.badBg else Status.goodBg, size = 56.dp)
                        Spacer(Modifier.width(14.dp))
                        Column(Modifier.weight(1f)) {
                            Text(if (mil) "Warning lamp ON" else "Warning lamp off", style = MaterialTheme.typography.titleLarge)
                            Text(listOf(if (codes == 0) "no emission codes" else "$codes emission code${if (codes == 1) "" else "s"}",
                                if (notReady == 0) "all monitors ready" else "$notReady monitor${if (notReady == 1) "" else "s"} not ready").joinToString(" · "),
                                style = MaterialTheme.typography.bodyMedium, color = MaterialTheme.colorScheme.onSurfaceVariant)
                        }
                    }
                    if (codes > 0) { Spacer(Modifier.height(12.dp))
                        SoftButton("Clear emission codes", Icons.Rounded.DeleteSweep, { clear = true }, Modifier.fillMaxWidth(), enabled = !ui.busy) }
                }
            }
            es.forEach { e ->
                item { SectionLabel(listOf(e.name.ifBlank { "Emission unit" }, e.id).joinToString(" · ")) }
                if (e.monitors.isNotEmpty()) item {
                    Panel {
                        Text("Readiness (${if (e.diesel) "diesel" else "petrol"})", style = MaterialTheme.typography.titleMedium)
                        Text("What the car has tested on itself since the codes were last cleared. Inspections want them ready.",
                            style = MaterialTheme.typography.bodySmall, color = MaterialTheme.colorScheme.onSurfaceVariant)
                        Spacer(Modifier.height(8.dp))
                        e.monitors.forEach { m ->
                            Row(Modifier.fillMaxWidth().padding(vertical = 4.dp), verticalAlignment = Alignment.CenterVertically) {
                                Text(m.name, Modifier.weight(1f), style = MaterialTheme.typography.bodyLarge)
                                if (m.complete) Pill("Ready", Status.good, Status.goodBg, Icons.Rounded.Check)
                                else Pill("Not ready", Status.warn, Status.warnBg, Icons.Rounded.HourglassTop)
                            }
                        }
                    }
                }
                listOf("Stored" to e.stored, "Pending (seen once, not confirmed)" to e.pending, "Permanent (cleared only by the car itself)" to e.permanent)
                    .filter { it.second.isNotEmpty() }.forEach { (title, cs) -> item { CodesPanel(title, cs) } }
                if (e.freezeDtc.isNotBlank()) item {
                    Panel {
                        Text("Freeze frame · ${e.freezeDtc}", style = MaterialTheme.typography.titleMedium)
                        Text("The conditions when the warning lamp came on.", style = MaterialTheme.typography.bodySmall, color = MaterialTheme.colorScheme.onSurfaceVariant)
                        Spacer(Modifier.height(6.dp))
                        e.freeze.forEach { (n, v) -> ValueRow(n, v) }
                    }
                }
                if (e.vin.isNotBlank() || e.calId.isNotEmpty() || e.cvn.isNotEmpty()) item {
                    Panel {
                        Text("Vehicle information", style = MaterialTheme.typography.titleMedium); Spacer(Modifier.height(6.dp))
                        if (e.vin.isNotBlank()) ValueRow("VIN", e.vin)
                        e.calId.forEachIndexed { i, c -> ValueRow("Calibration ID" + if (e.calId.size > 1) " ${i + 1}" else "", c) }
                        e.cvn.forEachIndexed { i, c -> ValueRow("CVN" + if (e.cvn.size > 1) " ${i + 1}" else "", c) }
                    }
                }
                if (e === liveEcu) item {
                    Panel {
                        Text("Live values", style = MaterialTheme.typography.titleMedium)
                        Text("Tap values to choose which are read (fewer is faster).", style = MaterialTheme.typography.bodySmall,
                            color = MaterialTheme.colorScheme.onSurfaceVariant)
                        Spacer(Modifier.height(6.dp))
                        e.pids.sortedBy { it.id !in sel }.forEach { p ->
                            val on = p.id in sel
                            Row(Modifier.fillMaxWidth().padding(vertical = 2.dp), verticalAlignment = Alignment.CenterVertically) {
                                Checkbox(checked = on, enabled = !ui.obdLiveOn, onCheckedChange = { c -> chosen = if (c) sel + p.id else sel - p.id })
                                Text(p.name, Modifier.weight(1f), style = MaterialTheme.typography.bodyMedium)
                                Text(ui.obdLive[p.id] ?: "–", style = MaterialTheme.typography.titleSmall, fontFamily = FontFamily.Monospace)
                            }
                        }
                    }
                }
            }
        }
        if (liveEcu != null) BottomBar {
            if (ui.obdLiveOn) BigButton("Stop", Icons.Rounded.Stop, vm::obdStop, color = Status.bad, contentColor = MaterialTheme.colorScheme.surface)
            else BigButton("Start live values", Icons.Rounded.PlayArrow, { vm.obdLive(liveEcu.index, sel.sorted()) }, enabled = !ui.busy && sel.isNotEmpty())
        }
    }
    if (clear) ConfirmDialog("Clear the emission codes?",
        "This clears the emission fault memory of every OBD unit and resets the readiness monitors: the car has to be driven " +
            "until they are ready again before an inspection. Fix the cause first.", "Clear",
        onConfirm = { clear = false; vm.obdClear() }, onDismiss = { clear = false }, icon = Icons.Rounded.DeleteSweep)
}

@Composable
private fun CodesPanel(title: String, cs: List<ObdCode>) {
    Panel {
        Text(title, style = MaterialTheme.typography.titleMedium); Spacer(Modifier.height(6.dp))
        cs.forEach { c ->
            Row(Modifier.fillMaxWidth().padding(vertical = 4.dp)) {
                Text(c.code, style = MaterialTheme.typography.titleSmall, fontFamily = FontFamily.Monospace, modifier = Modifier.width(76.dp))
                Text(c.text.ifBlank { "(no text in the vehicle data)" }, style = MaterialTheme.typography.bodyMedium,
                    color = if (c.text.isBlank()) MaterialTheme.colorScheme.onSurfaceVariant else MaterialTheme.colorScheme.onSurface)
            }
        }
    }
}

@Composable
private fun ValueRow(name: String, value: String) {
    Row(Modifier.fillMaxWidth().padding(vertical = 3.dp)) {
        Text(name, Modifier.weight(1f), style = MaterialTheme.typography.bodyMedium, color = MaterialTheme.colorScheme.onSurfaceVariant)
        Text(value, style = MaterialTheme.typography.bodyMedium, fontFamily = FontFamily.Monospace)
    }
}
