package com.minidaw.app

import android.content.ContentValues
import android.os.Build
import android.provider.MediaStore
import androidx.compose.foundation.layout.*
import androidx.compose.material3.*
import androidx.compose.runtime.*
import androidx.compose.ui.Modifier
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext
import java.text.SimpleDateFormat
import java.util.Date
import java.util.Locale
import kotlin.math.ceil
import kotlin.math.max
import kotlin.math.min

/** Результат сборки MIDI: имена и каналы дорожек, ноты (track, start, len, pitch, vel) и их число. */
class MidiPack(val names: Array<String>, val channels: IntArray, val notes: FloatArray, val count: Int)

private fun looped(dst: ArrayList<Float>, tr: Int, n4: FloatArray, n: Int, loopLen: Float, at: Float, span: Float) {
    if (loopLen <= 0f || span <= 0f) return
    var k = 0
    while (k * loopLen < span) {
        for (i in 0 until n) {
            val st = n4[i * 4]; if (st >= loopLen) continue
            val s = k * loopLen + st; if (s >= span) continue
            val l = min(n4[i * 4 + 1], span - s); if (l <= 0f) continue
            dst.add(tr.toFloat()); dst.add(at + s); dst.add(l); dst.add(n4[i * 4 + 2]); dst.add(n4[i * 4 + 3])
        }
        k++
    }
}

/** Собирает ноты всех MIDI-дорожек. useArr: по таймлайну Arrangement (диапазон selStart..selEnd, если rangeOnly), иначе сцены Session подряд. */
fun UiState.collectMidi(useArr: Boolean, rangeOnly: Boolean): MidiPack {
    val trs = tracks.filter { it.isInst }
    val names = Array(trs.size) { trs[it].name }
    var nextCh = 0
    val chans = IntArray(trs.size) {
        val nm = trs[it].name.lowercase()
        if (nm.contains("drum") || nm.contains("kick") || nm.contains("перк") || nm.contains("удар") || nm.contains("барабан")) 9
        else { if (nextCh == 9) nextCh++; val c = nextCh % 16; nextCh++; c }
    }
    val out = ArrayList<Float>(); val buf = FloatArray(512 * 4)
    if (useArr) {
        val lo = if (rangeOnly) arr.selStart else 0f; val hi = if (rangeOnly) arr.selEnd else Float.MAX_VALUE
        for ((ti, t) in trs.withIndex()) for (p in arr.places) {
            if (p.track != t.id || t.clips[p.scene].type != 2) continue
            val n = Native.getNotes(t.id, p.scene, buf); val tmp = ArrayList<Float>()
            looped(tmp, ti, buf, n, t.clips[p.scene].lenBeats, p.start, p.len)
            var i = 0
            while (i < tmp.size) { val s = tmp[i + 1]; val l = tmp[i + 2]
                if (s >= lo && s < hi) { out.add(tmp[i]); out.add(s - (if (rangeOnly) lo else 0f)); out.add(min(l, hi - s)); out.add(tmp[i + 3]); out.add(tmp[i + 4]) }
                i += 5 }
        }
    } else {
        var at = 0f
        for (s in 0 until Native.MAX_SCENES) {
            val withNotes = trs.filter { it.clips[s].type == 2 }; if (withNotes.isEmpty()) continue
            val len = withNotes.maxOf { it.clips[s].lenBeats }
            for ((ti, t) in trs.withIndex()) if (t.clips[s].type == 2) { val n = Native.getNotes(t.id, s, buf); looped(out, ti, buf, n, t.clips[s].lenBeats, at, len) }
            at += len
        }
    }
    return MidiPack(names, chans, out.toFloatArray(), out.size / 5)
}

suspend fun UiState.writeMidi(name: String, pack: MidiPack): Boolean = withContext(Dispatchers.IO) {
    val bytes = Native.midiBuild(bpm.toDouble(), 4, 4, name, pack.names, pack.channels, pack.notes, pack.count)
    val r = ctx.contentResolver
    val cv = ContentValues().apply {
        put(MediaStore.Audio.Media.DISPLAY_NAME, name.replace(Regex("[^A-Za-z0-9._ -]"), "_") + ".mid"); put(MediaStore.Audio.Media.MIME_TYPE, "audio/midi")
        if (Build.VERSION.SDK_INT >= 29) { put(MediaStore.Audio.Media.RELATIVE_PATH, "Music/MiniDAW"); put(MediaStore.Audio.Media.IS_PENDING, 1) }
    }
    val uri = r.insert(MediaStore.Audio.Media.EXTERNAL_CONTENT_URI, cv) ?: return@withContext false
    val ok = try { r.openOutputStream(uri)?.use { it.write(bytes) } != null } catch (e: Exception) { false }
    if (Build.VERSION.SDK_INT >= 29) r.update(uri, ContentValues().apply { put(MediaStore.Audio.Media.IS_PENDING, 0) }, null, null)
    if (!ok) r.delete(uri, null, null)
    ok
}

@Composable
fun MidiExportDialog(ui: UiState) {
    var name by remember { mutableStateOf("TreeDAW") }
    var src by remember { mutableIntStateOf(if (ui.arr.places.isNotEmpty()) 0 else 1) }   // 0 Arrangement, 1 Session
    var range by remember { mutableStateOf(false) }
    val nMidi = ui.tracks.count { it.isInst }
    AlertDialog(onDismissRequest = { ui.dialog = null }, title = { Text(L("Экспорт MIDI (.mid, Type 1)", "Export MIDI (.mid, Type 1)")) },
        text = {
            Column(verticalArrangement = Arrangement.spacedBy(6.dp)) {
                OutlinedTextField(name, { name = it }, label = { Text(L("Имя файла", "File name")) }, singleLine = true)
                Row(horizontalArrangement = Arrangement.spacedBy(4.dp)) {
                    FilterChip(src == 0, { src = 0 }, { Text("Arrangement") }); FilterChip(src == 1, { src = 1 }, { Text(L("Session (сцены подряд)", "Session (scenes in order)")) })
                }
                if (src == 0) Row(verticalAlignment = androidx.compose.ui.Alignment.CenterVertically) {
                    Checkbox(range, { range = it }); Text(L("Только диапазон ${"%.1f".format(ui.arr.selStart)}–${"%.1f".format(ui.arr.selEnd)}", "Selected range only ${"%.1f".format(ui.arr.selStart)}–${"%.1f".format(ui.arr.selEnd)}"), fontSize = 12.sp)
                }
                Text(L("$nMidi MIDI-дорожек, темп ${"%.1f".format(ui.bpm)} BPM, размер 4/4. Один файл, по дорожке на трек, с именами.",
                    "$nMidi MIDI tracks, ${"%.1f".format(ui.bpm)} BPM, 4/4. One file, one MIDI track per project track, named."), fontSize = 11.sp)
            }
        },
        confirmButton = {
            TextButton(onClick = {
                val pack = ui.collectMidi(src == 0, range); ui.dialog = null
                if (pack.count == 0) { ui.message = L("Нет MIDI-нот для экспорта", "No MIDI notes to export") }
                else ui.scope.launch { val ok = ui.writeMidi(name.ifBlank { "TreeDAW" }, pack); ui.message = if (ok) L("Сохранено: Music/MiniDAW/$name.mid (${pack.count} нот)", "Saved: Music/MiniDAW/$name.mid (${pack.count} notes)") else L("Не удалось сохранить .mid", "Could not save .mid") }
            }, enabled = nMidi > 0) { Text(L("Экспорт", "Export")) }
        },
        dismissButton = { TextButton(onClick = { ui.dialog = null }) { Text(L("Отмена", "Cancel")) } })
}

/** Quick Stems Bundle: все активные дорожки (и при желании микс) одним действием в папку Music/MiniDAW/<проект>_<дата>/NN_имя.wav. */
@Composable
fun StemsBundleDialog(ui: UiState) {
    var bits by remember { mutableIntStateOf(24) }
    var useArr by remember { mutableStateOf(ui.arr.places.isNotEmpty()) }
    var withMix by remember { mutableStateOf(true) }
    val active = ui.tracks.filter { !it.isGroup && it.cfg[7] > 0.5f && (if (useArr) ui.arr.places.any { p -> p.track == it.id } else it.clips.any { c -> !c.empty }) }
    val sceneLen = ui.tracks.filter { !it.isGroup }.maxOfOrNull { it.clips.getOrNull(ui.selScene.coerceAtLeast(0))?.lenBeats ?: 0f } ?: 0f
    val beats = if (useArr) max(1f, ui.arr.selEnd - ui.arr.selStart) else max(1f, sceneLen)
    AlertDialog(onDismissRequest = { ui.dialog = null }, title = { Text("Quick Stems Bundle") },
        text = {
            Column(verticalArrangement = Arrangement.spacedBy(6.dp)) {
                Row(horizontalArrangement = Arrangement.spacedBy(4.dp)) {
                    FilterChip(useArr, { useArr = true }, { Text("Arrangement ${"%.1f".format(ui.arr.selStart)}–${"%.1f".format(ui.arr.selEnd)}") })
                    FilterChip(!useArr, { useArr = false }, { Text("Scene ${ui.selScene + 1}") })
                }
                Row(horizontalArrangement = Arrangement.spacedBy(4.dp)) { for (b in intArrayOf(16, 24, 32)) FilterChip(bits == b, { bits = b }, { Text(if (b == 32) "32f" else "$b-bit") }) }
                Row(verticalAlignment = androidx.compose.ui.Alignment.CenterVertically) { Checkbox(withMix, { withMix = it }); Text(L("Добавить микс 00_Mix", "Include 00_Mix master"), fontSize = 12.sp) }
                Text(L("${active.size} активных дорожек, ${"%.1f".format(beats)} долей. Папка создаётся автоматически.", "${active.size} active tracks, ${"%.1f".format(beats)} beats. The folder is created automatically."), fontSize = 11.sp)
            }
        },
        confirmButton = {
            TextButton(onClick = {
                ui.dialog = null; ui.busy = true
                val folder = "TreeDAW_" + SimpleDateFormat("yyyyMMdd-HHmm", Locale.US).format(Date())
                ui.scope.launch {
                    var ok = 0; val start = if (useArr) -2 else ui.selScene.coerceAtLeast(0)
                    if (useArr) ui.arrPush()
                    fun prep() { if (useArr) Native.setArrExportStart(ui.arr.selStart.toDouble()) }
                    if (withMix) { prep(); if (ui.exportFile("00_Mix", bits, 0, 0, start, beats.toDouble(), 2.0, false, false, true, false, folder) >= 0) ok++ }
                    for ((i, t) in active.withIndex()) { prep(); if (ui.exportFile("%02d_%s".format(i + 1, t.name), bits, 1, t.id, start, beats.toDouble(), 2.0, false, true, true, false, folder) >= 0) ok++ }
                    ui.busy = false; ui.message = L("Бандл: $ok файл(ов) в Music/MiniDAW/$folder", "Bundle: $ok file(s) in Music/MiniDAW/$folder")
                }
            }, enabled = active.isNotEmpty()) { Text(L("Экспорт", "Export")) }
        },
        dismissButton = { TextButton(onClick = { ui.dialog = null }) { Text(L("Отмена", "Cancel")) } })
}
