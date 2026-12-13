package com.opis.diag.ui.screen

import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.*
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.items
import androidx.compose.foundation.selection.selectable
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.text.KeyboardOptions
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.rounded.*
import androidx.compose.material3.*
import androidx.compose.runtime.*
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.focus.focusRequester
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.text.input.KeyboardType
import androidx.compose.ui.unit.dp
import androidx.compose.ui.window.Dialog
import androidx.compose.ui.window.DialogProperties
import com.opis.diag.data.CodingData
import com.opis.diag.data.CodingField
import com.opis.diag.ui.ConfirmDialog
import com.opis.diag.ui.Names
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.verticalScroll
import com.opis.diag.ui.theme.Status
import com.opis.diag.data.BackupCompare

/**
 * Long coding, field by field, as the unit's own data describes it: every named bit group with its current
 * meaning. Changes are collected here and written together; the unit keeps every field that was not touched.
 */
@Composable
fun CodingEditor(title: String, data: CodingData, onDismiss: () -> Unit,
                 onCheckRaw: ((String, (BackupCompare) -> Unit) -> Unit)? = null, onWriteRaw: ((String) -> Unit)? = null,
                 onWrite: (Map<Int, Long>, Map<Int, String>) -> Unit) {
    var whole by remember { mutableStateOf(false) }
    val changes = remember(data) { mutableStateMapOf<Int, Long>() }
    val texts = remember(data) { mutableStateMapOf<Int, String>() }
    var editText by remember { mutableStateOf<CodingField?>(null) }
    var q by remember { mutableStateOf("") }
    var pick by remember { mutableStateOf<CodingField?>(null) }
    var confirm by remember { mutableStateOf(false) }
    Dialog(onDismissRequest = onDismiss, properties = DialogProperties(usePlatformDefaultWidth = false)) {
        Surface(Modifier.fillMaxSize(), color = MaterialTheme.colorScheme.background) {
            Column(Modifier.fillMaxSize().systemBarsPadding()) {
                Row(Modifier.fillMaxWidth().padding(8.dp), verticalAlignment = Alignment.CenterVertically) {
                    IconButton(onClick = onDismiss) { Icon(Icons.Rounded.Close, "Close") }
                    Column(Modifier.weight(1f)) {
                        Text(Names.pretty(title), style = MaterialTheme.typography.titleLarge)
                        Text("${data.fields.size} settings", style = MaterialTheme.typography.bodySmall, color = MaterialTheme.colorScheme.onSurfaceVariant)
                    }
                }
                Text(data.raw, Modifier.padding(horizontal = 20.dp), fontFamily = FontFamily.Monospace,
                    style = MaterialTheme.typography.bodySmall, color = MaterialTheme.colorScheme.onSurfaceVariant)
                if (onCheckRaw != null && onWriteRaw != null) TextButton(onClick = { whole = true }, modifier = Modifier.padding(horizontal = 8.dp)) {
                    Icon(Icons.Rounded.EditNote, null, Modifier.size(18.dp)); Spacer(Modifier.width(6.dp)); Text("Enter the whole coding")
                }
                OutlinedTextField(q, { q = it }, Modifier.fillMaxWidth().padding(16.dp), singleLine = true, shape = RoundedCornerShape(14.dp),
                    placeholder = { Text("Search settings") }, leadingIcon = { Icon(Icons.Rounded.Search, null) })
                val shown = data.fields.filter { q.isBlank() || it.name.contains(q, true) }
                LazyColumn(Modifier.weight(1f), contentPadding = PaddingValues(horizontal = 16.dp, vertical = 4.dp),
                    verticalArrangement = Arrangement.spacedBy(8.dp)) {
                    items(shown, key = { it.i }) { f ->
                        val v = changes[f.i] ?: f.value
                        val changed = if (f.text) texts.containsKey(f.i) else changes.containsKey(f.i) && changes[f.i] != f.value
                        Surface(shape = RoundedCornerShape(14.dp),
                            color = if (changed) MaterialTheme.colorScheme.primaryContainer else MaterialTheme.colorScheme.surface,
                            tonalElevation = 1.dp, modifier = Modifier.fillMaxWidth()) {
                            Row(Modifier.padding(horizontal = 16.dp, vertical = 10.dp), verticalAlignment = Alignment.CenterVertically) {
                                Column(Modifier.weight(1f)) {
                                    Text(Names.pretty(f.name), style = MaterialTheme.typography.bodyMedium)
                                    Text(if (f.text) "\"${texts[f.i] ?: f.str}\"" + if (changed) "   (was \"${f.str}\")" else ""
                                         else labelOf(f, v) + if (changed) "   (was ${labelOf(f, f.value)})" else "",
                                        style = MaterialTheme.typography.bodySmall, color = MaterialTheme.colorScheme.onSurfaceVariant)
                                }
                                when {
                                    f.text -> TextButton(onClick = { editText = f }) { Text("Change") }
                                    f.bits == 1 && (f.choices.isEmpty() || f.choices.size == 2) ->
                                        Switch(checked = v == 1L, onCheckedChange = { on -> set(changes, f, if (on) 1L else 0L) })
                                    else -> TextButton(onClick = { pick = f }) { Text("Change") }
                                }
                            }
                        }
                    }
                }
                val n = changes.count { (k, v) -> data.fields.getOrNull(k)?.value != v } + texts.size
                Row(Modifier.fillMaxWidth().padding(16.dp), horizontalArrangement = Arrangement.spacedBy(12.dp)) {
                    OutlinedButton(onClick = { changes.clear(); texts.clear() }, enabled = n > 0, modifier = Modifier.weight(1f)) { Text("Undo all") }
                    Button(onClick = { confirm = true }, enabled = n > 0, modifier = Modifier.weight(1f)) { Text(if (n == 0) "No changes" else "Write ($n)") }
                }
            }
        }
    }
    if (whole && onCheckRaw != null && onWriteRaw != null) WholeCodingDialog(data, { whole = false }, onCheckRaw) { hex -> whole = false; onWriteRaw(hex) }
    pick?.let { f -> FieldDialog(f, changes[f.i] ?: f.value, { pick = null }) { v -> set(changes, f, v); pick = null } }
    editText?.let { f -> TextFieldDialog(f, texts[f.i] ?: f.str, { editText = null }) { t -> if (t == f.str) texts.remove(f.i) else texts[f.i] = t; editText = null } }
    if (confirm) {
        val list = data.fields.filter { !it.text && changes.containsKey(it.i) && changes[it.i] != it.value }
        val tlist = data.fields.filter { it.text && texts.containsKey(it.i) }
        ConfirmDialog("Write the coding?",
            (list.map { "${Names.pretty(it.name)}: ${labelOf(it, it.value)} → ${labelOf(it, changes.getValue(it.i))}" } +
             tlist.map { "${Names.pretty(it.name)}: \"${it.str}\" → \"${texts.getValue(it.i)}\"" }).joinToString("\n") +
                "\n\nOnly the settings above change; the rest of the coding stays as the unit has it. Code only what matches the parts " +
                "fitted to this car.",
            "Write", { onWrite(list.associate { it.i to changes.getValue(it.i) }, tlist.associate { it.i to texts.getValue(it.i) }) }, { confirm = false }, Icons.Rounded.EditNote)
    }
}

private fun set(changes: MutableMap<Int, Long>, f: CodingField, v: Long) { if (v == f.value) changes.remove(f.i) else changes[f.i] = v }

private fun labelOf(f: CodingField, v: Long): String =
    f.choices.firstOrNull { it.v == v }?.label ?: if (f.bits == 1 && f.choices.isEmpty()) (if (v == 1L) "on" else "off") else "$v"

@Composable
private fun FieldDialog(f: CodingField, cur: Long, onDismiss: () -> Unit, onPick: (Long) -> Unit) {
    var text by remember { mutableStateOf(cur.toString()) }
    val max = if (f.bits >= 63) Long.MAX_VALUE else (1L shl f.bits) - 1
    AlertDialog(onDismissRequest = onDismiss, title = { Text(Names.pretty(f.name)) },
        text = {
            if (f.choices.isNotEmpty()) LazyColumn(Modifier.heightIn(max = 420.dp)) {
                items(f.choices) { c ->
                    Row(Modifier.fillMaxWidth().selectable(selected = c.v == cur, onClick = { onPick(c.v) }).padding(vertical = 10.dp),
                        verticalAlignment = Alignment.CenterVertically) {
                        RadioButton(selected = c.v == cur, onClick = { onPick(c.v) })
                        Spacer(Modifier.width(8.dp)); Text(c.label)
                    }
                }
            } else OutlinedTextField(text, { t -> text = t.filter { it.isDigit() }.take(19) }, singleLine = true,
                label = { Text("Value 0…$max") }, keyboardOptions = KeyboardOptions(keyboardType = KeyboardType.Number))
        },
        confirmButton = { if (f.choices.isEmpty()) TextButton(onClick = { text.toLongOrNull()?.takeIf { it in 0..max }?.let(onPick) },
            enabled = text.toLongOrNull()?.let { it in 0..max } == true) { Text("OK") } },
        dismissButton = { TextButton(onClick = onDismiss) { Text("Cancel") } })
}

/** A fixed-length text setting (serial number, part number ...): plain characters, at most the field's length. */
@Composable
private fun TextFieldDialog(f: CodingField, cur: String, onDismiss: () -> Unit, onDone: (String) -> Unit) {
    val len = f.bits / 8
    // the old text is selected: typing replaces it
    var tv by remember { mutableStateOf(androidx.compose.ui.text.input.TextFieldValue(cur, androidx.compose.ui.text.TextRange(0, cur.length))) }
    val focus = remember { androidx.compose.ui.focus.FocusRequester() }
    LaunchedEffect(Unit) { focus.requestFocus() }
    AlertDialog(onDismissRequest = onDismiss, title = { Text(Names.pretty(f.name)) },
        text = {
            OutlinedTextField(tv, { t -> tv = t.copy(text = t.text.filter { it.code in 0x20..0x7E }.take(len)) }, singleLine = true,
                modifier = Modifier.focusRequester(focus),
                label = { Text("Up to $len characters") }, supportingText = { Text("${tv.text.length} / $len") })
        },
        confirmButton = { TextButton(onClick = { onDone(tv.text) }) { Text("OK") } },
        dismissButton = { TextButton(onClick = onDismiss) { Text("Cancel") } })
}

/**
 * The whole coding as hex (from another car with the same part, or from the repair literature). It is first compared
 * with the unit, setting by setting, and only written after that list was seen.
 */
@Composable
private fun WholeCodingDialog(data: CodingData, onDismiss: () -> Unit, onCheck: (String, (BackupCompare) -> Unit) -> Unit, onWrite: (String) -> Unit) {
    val bytes = data.raw.split(' ').count { it.isNotBlank() }
    var text by remember { mutableStateOf(data.raw) }
    var check by remember { mutableStateOf<BackupCompare?>(null) }
    var checking by remember { mutableStateOf(false) }
    val digits = text.filter { it.isLetterOrDigit() }
    val hexOnly = digits.all { it in '0'..'9' || it in 'A'..'F' }
    val valid = hexOnly && digits.length == bytes * 2
    AlertDialog(onDismissRequest = onDismiss, shape = RoundedCornerShape(26.dp),
        title = { Text("Whole coding") },
        text = {
            Column(Modifier.verticalScroll(rememberScrollState()), verticalArrangement = Arrangement.spacedBy(10.dp)) {
                Text("All $bytes bytes, in hex. Only use a coding made for this part and this car's equipment.",
                    style = MaterialTheme.typography.bodyMedium, color = MaterialTheme.colorScheme.onSurfaceVariant)
                OutlinedTextField(text, { text = it.uppercase().filter { c -> c.isLetterOrDigit() || c == ' ' }; check = null },
                    textStyle = MaterialTheme.typography.bodyMedium.copy(fontFamily = FontFamily.Monospace), minLines = 3,
                    isError = digits.isNotEmpty() && !valid,
                    supportingText = { Text(if (valid) "$bytes bytes" else "${digits.length / 2} of $bytes bytes" + if (!hexOnly) " · only 0-9 and A-F" else "") },
                    shape = RoundedCornerShape(12.dp), modifier = Modifier.fillMaxWidth())
                check?.let { c ->
                    when {
                        c.result < 0 -> Text("The unit could not be compared (does it answer?).", color = Status.bad)
                        c.result == 0 -> Text("The unit is already coded so: nothing to write.", color = Status.good)
                        else -> Column {
                            Text("This changes ${c.diff.size} ${if (c.diff.size == 1) "setting" else "settings"}:", style = MaterialTheme.typography.titleSmall)
                            c.diff.forEach { d -> Text("• " + Names.pretty(d.substringBefore(':')) + ":" + d.substringAfter(':', ""),
                                style = MaterialTheme.typography.bodySmall) }
                        }
                    }
                }
            }
        },
        confirmButton = {
            val c = check
            if (c == null || c.result < 0) Button(onClick = { checking = true; onCheck(digits) { r -> check = r; checking = false } },
                enabled = valid && !checking, shape = RoundedCornerShape(14.dp)) { Text(if (checking) "Comparing…" else "Compare") }
            else Button(onClick = { onWrite(digits) }, enabled = c.result > 0, shape = RoundedCornerShape(14.dp)) { Text("Write") }
        },
        dismissButton = { TextButton(onClick = onDismiss) { Text("Cancel") } })
}
