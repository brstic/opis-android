package com.opis.diag.ui.screen

import androidx.compose.foundation.layout.*
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.rounded.*
import androidx.compose.material3.*
import androidx.compose.runtime.*
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.vector.ImageVector
import androidx.compose.ui.unit.dp
import com.opis.diag.Link
import com.opis.diag.MainViewModel
import com.opis.diag.UiState
import com.opis.diag.data.InputDef
import com.opis.diag.data.Job
import com.opis.diag.ui.*

/** A group of jobs on the Service screen. */
private class JobGroup(val title: String, val icon: ImageVector, val jobs: List<Job>)

/** Workshop order: what is done most often first. Each job id belongs to one group, in this order inside it. */
private val GROUPS: List<Triple<String, ImageVector, List<String>>> = listOf(
    Triple("Maintenance", Icons.Rounded.EventRepeat, listOf("oil_esi", "insp_fix", "svc_reset", "battery", "battery_adapt")),
    Triple("Brakes", Icons.Rounded.DiscFull, listOf("epb_service", "brake_bleed")),
    Triple("Tyres", Icons.Rounded.TireRepair, listOf("tpms", "tpms_reset")),
    Triple("Chassis and steering", Icons.Rounded.Height, listOf("sas")),
    Triple("Engine and gearbox", Icons.Rounded.Speed, listOf("throttle", "dpf", "gearbox", "fuel_fill")),
    Triple("After replacing a part", Icons.Rounded.Build, listOf("dpf_new", "dpf_sensor", "lambda_new", "turbo_new", "egr_new", "glow_new", "scr_new")),
    Triple("Climate", Icons.Rounded.AcUnit, listOf("ac_runin")),
    Triple("Lights and body", Icons.Rounded.Lightbulb, listOf("headlight", "windows", "sunroof")),
    Triple("Vehicle", Icons.Rounded.DirectionsCar, listOf("transport")),
)

private fun jobGroups(jobs: List<Job>): List<JobGroup> {
    val byId = jobs.associateBy { it.id }
    val out = GROUPS.mapNotNull { (t, ic, ids) -> ids.mapNotNull { byId[it] }.takeIf { it.isNotEmpty() }?.let { JobGroup(t, ic, it) } }
    val known = GROUPS.flatMap { it.third }.toSet()
    val rest = jobs.filter { it.id !in known }.sortedBy { it.title }
    return if (rest.isEmpty()) out else out + JobGroup("Other", Icons.Rounded.Handyman, rest)
}

/** Guided service jobs of this car: one tap each, with the conditions shown before it starts. */
@Composable
fun ServiceScreen(ui: UiState, vm: MainViewModel, onBack: () -> Unit, onConnect: () -> Unit, onOpenSetting: (Int, String) -> Unit = { _, _ -> }) {
    var confirm by remember { mutableStateOf<Triple<Job, DoubleArray?, Array<String>?>?>(null) }
    var ask by remember { mutableStateOf<Pair<Job, List<InputDef>>?>(null) }
    val start: (Job) -> Unit = { j -> if (j.asks > 0) vm.loadJobInputs(j) { ins -> if (ins.isEmpty()) confirm = Triple(j, null, null) else ask = j to ins }
                                      else confirm = Triple(j, null, null) }
    Column(Modifier.fillMaxSize()) {
        TopBar("Service", ui.vehicle?.title, onBack)
        if (ui.link == Link.None) { EmptyState(Icons.Rounded.UsbOff, "Connect the adapter",
            "Service jobs talk to the car. Plug in the adapter, turn the ignition on, then connect.") { BigButton("Connect", Icons.Rounded.Usb, onConnect) }
            return@Column }
        LazyColumn(contentPadding = PaddingValues(16.dp), verticalArrangement = Arrangement.spacedBy(12.dp)) {
            item {
                Text("Each job runs the whole workshop procedure from start to finish and tells you what is missing if a condition is not met.",
                    style = MaterialTheme.typography.bodyMedium, color = MaterialTheme.colorScheme.onSurfaceVariant)
            }
            if (ui.running != null) item { RunCard(ui, vm) }
            if (ui.jobs.isEmpty()) item { EmptyState(Icons.Rounded.Handyman, "No guided jobs", "The data of this car has no guided jobs.") }
            jobGroups(ui.jobs).forEach { g ->
                item(key = "h_" + g.title) {
                    Row(Modifier.padding(start = 4.dp, top = 10.dp), verticalAlignment = Alignment.CenterVertically) {
                        Icon(g.icon, null, tint = MaterialTheme.colorScheme.primary, modifier = Modifier.size(20.dp))
                        Spacer(Modifier.width(8.dp))
                        Text(g.title, style = MaterialTheme.typography.titleMedium, color = MaterialTheme.colorScheme.onSurface, modifier = Modifier.weight(1f))
                        Text("${g.jobs.size}", style = MaterialTheme.typography.labelLarge, color = MaterialTheme.colorScheme.onSurfaceVariant)
                    }
                }
                item(key = "g_" + g.title) {
                    Panel(padding = 0.dp) {
                        g.jobs.forEachIndexed { k, j ->
                            if (k > 0) HorizontalDivider(Modifier.padding(horizontal = 18.dp), color = MaterialTheme.colorScheme.outlineVariant)
                            ListRow(g.icon, j.title, listOfNotNull(Names.units(j.units).takeIf { it.isNotBlank() },
                                if (j.openMod >= 0) "setting" else if (j.steps > 1) "${j.steps} steps" else null, if (j.asks > 0) "you choose" else null).joinToString(" · "),
                                onClick = { if (!ui.busy) { if (j.openMod >= 0) onOpenSetting(j.openMod, j.openName) else start(j) } },
                                trailing = { if (j.openMod >= 0) Icon(Icons.Rounded.Tune, "Open the setting", tint = MaterialTheme.colorScheme.primary)
                                             else Icon(Icons.Rounded.PlayArrow, "Run", tint = MaterialTheme.colorScheme.primary) })
                        }
                    }
                }
            }
        }
    }
    ask?.let { (j, ins) ->
        InputDialog(j.title, ins, onDismiss = { ask = null }) { nums, texts -> ask = null; confirm = Triple(j, nums, texts) }
    }
    confirm?.let { (j, nums, texts) ->
        ConfirmDialog(j.title, j.note.ifBlank { "Runs the procedure in the control unit." },
            "Start", { vm.runJob(j, nums, texts) }, { confirm = null }, Icons.Rounded.Handyman)
    }
}
