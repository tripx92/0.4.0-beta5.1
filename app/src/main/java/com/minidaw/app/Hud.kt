package com.minidaw.app

import android.net.Uri
import androidx.activity.compose.rememberLauncherForActivityResult
import androidx.activity.result.contract.ActivityResultContracts
import androidx.compose.foundation.Canvas
import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.*
import androidx.compose.material3.Text
import androidx.compose.runtime.*
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.geometry.Size
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.Path
import androidx.compose.ui.graphics.drawscope.DrawScope
import androidx.compose.ui.graphics.drawscope.Stroke
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext
import kotlin.math.*

/**
 * Панель анализаторов. Модули (идеи по мотивам обзора MiniMeters, код собственный):
 * Spectrum (L+R / L / R / M / S, наклон, пик-холд, самая громкая частота с нотой, целевая кривая из снимка или файла),
 * Spectrogram, Waveform (цвет по трём полосам), Loudness (LUFS M/S/I, LRA, PLR, True Peak, пики и RMS L/R),
 * Stereometer (Scaled / Linear / Lissajous, цвет по полосам, корреляция, баланс, ширина), Oscilloscope (подстройка под тон), VU.
 * Раскладки: BAR (полоса 66 dp), ONE (один модуль с настройками), QUAD (4 модуля).
 */
object HudMod { const val SPECTRUM = 0; const val SPECTROGRAM = 1; const val WAVE = 2; const val LOUD = 3; const val STEREO = 4; const val SCOPE = 5; const val VU = 6
    val names = listOf("SPECTRUM", "SPECTROGRAM", "WAVEFORM", "LOUDNESS", "STEREO", "SCOPE", "VU")
    val bar = intArrayOf(SPECTROGRAM, WAVE, LOUD, STEREO, VU, SCOPE, SPECTRUM)
    val barWeights = floatArrayOf(1.2f, 1.5f, 1.0f, 0.8f, 1.0f, 1.2f, 2.4f)
    val quad = intArrayOf(SPECTRUM, WAVE, STEREO, LOUD) }

/** Состояние телеметрии: все измерения считает C++ (Meters.h), здесь только опрос и настройки. */
class HudState {
    val NB = 256
    val spec = FloatArray(3 * NB + 5)
    val stats = FloatArray(16)
    val SC = 512; val scopeBuf = FloatArray(2 * SC); val scopeInfo = FloatArray(2)
    val VN = 1024; val vx = FloatArray(VN); val vy = FloatArray(VN); val vb = FloatArray(VN)
    val SG_COLS = 128; val SG_ROWS = 64
    val sg = Array(SG_COLS) { FloatArray(SG_ROWS) }; private var sgPos = 0
    val WMAX = 2048; val wave = FloatArray(WMAX * 5); var waveN = 0
    var peakText by mutableStateOf("-- Hz")
    var vuDb by mutableFloatStateOf(-60f)
    // настройки (в интерфейсе)
    var layout by mutableIntStateOf(0)       // 0 BAR, 1 ONE, 2 QUAD
    var sel by mutableIntStateOf(HudMod.SPECTRUM)
    var specChannel by mutableIntStateOf(0); var slopeIdx by mutableIntStateOf(2)
    var vecMode by mutableIntStateOf(0); var scopeTrack by mutableStateOf(true); var scopePeriods by mutableIntStateOf(1)
    var waveSpeed by mutableIntStateOf(1); var recMode by mutableIntStateOf(0); var hasTarget by mutableStateOf(false)
    private var clearPeaks = false; private var frame = 0
    val slopes = floatArrayOf(0f, 3f, 4.5f, 6f); val waveCols = intArrayOf(512, 1024, 2048); val periodsList = floatArrayOf(1f, 2f, 4f)
    private val noteNames = arrayOf("C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B")

    fun clearPeakHold() { clearPeaks = true }
    fun setRec(mode: Int) { recMode = mode; Native.metersCapture(when (mode) { 1 -> 10; 2 -> 60; else -> 0 }, 48000) }

    fun update() {
        Native.metersCfg(specChannel, slopes[slopeIdx], 0.6f, 0.12f, 0.4f)
        Native.metersStats(stats)
        val db = 0.5f * (stats[6] + stats[7]); vuDb = if (db > vuDb) db else max(db, vuDb - 1.5f)
        val needSpec = layout != 1 || sel == HudMod.SPECTRUM || sel == HudMod.SPECTROGRAM
        if (needSpec && frame % 2 == 0) { Native.metersSpectrum(spec, clearPeaks); clearPeaks = false; specText(); pushSg() }
        if (layout == 0 || (layout == 1 && sel == HudMod.SCOPE) || layout == 2) Native.metersScope(scopeBuf, SC, 1024, periodsList[scopePeriods], scopeTrack, scopeInfo)
        if (layout == 0 || (layout == 1 && sel == HudMod.STEREO) || layout == 2) Native.metersVector(vx, vy, vb, VN, vecMode)
        waveN = Native.metersWave(wave, waveCols[waveSpeed])
        frame++
    }
    fun noteOf(hz: Float): String { val midi = 69.0 + 12.0 * ln(hz / 440.0) / ln(2.0); val n = midi.roundToInt(); val c = ((midi - n) * 100).roundToInt()
        return String.format("%s%d %+dc", noteNames[((n % 12) + 12) % 12], n / 12 - 1, c) }
    private fun specText() {
        val hz = spec[3 * NB]; val d = spec[3 * NB + 1]
        peakText = if (hz < 20f) "-- Hz" else String.format("%.1f dB | %.1f Hz | %s", d, hz, noteOf(hz))
    }
    private fun pushSg() {
        val col = sg[sgPos]; sgPos = (sgPos + 1) % SG_COLS; val per = NB / SG_ROWS
        for (r in 0 until SG_ROWS) { var mx = -120f; for (k in 0 until per) mx = max(mx, spec[r * per + k]); col[r] = ((mx + 80f) / 90f).coerceIn(0f, 1f) }
    }
    fun sgColumn(i: Int): FloatArray = sg[(sgPos + i) % SG_COLS]
}

private fun fmtL(v: Float) = if (v <= -100f) "-inf" else String.format("%.1f", v)

@Composable
fun HudPanel(ui: UiState) {
    if (!ui.hudOpen) return
    val h = ui.hud; ui.tick
    when (h.layout) {
        0 -> Row(Modifier.fillMaxWidth().height(66.dp).background(Color.Black), horizontalArrangement = Arrangement.spacedBy(1.dp)) {
            for (i in HudMod.bar.indices) { val m = HudMod.bar[i]
                HudModule(ui, m, false, Modifier.weight(HudMod.barWeights[i]).fillMaxHeight().clickable { h.sel = m; h.layout = 1 }) }
        }
        1 -> Column(Modifier.fillMaxWidth().height(190.dp).background(Color.Black)) {
            HudHeader(ui); HudSettings(ui)
            HudModule(ui, h.sel, true, Modifier.fillMaxWidth().weight(1f))
        }
        else -> Column(Modifier.fillMaxWidth().height(230.dp).background(Color.Black)) {
            HudHeader(ui)
            Row(Modifier.weight(1f).fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(1.dp)) {
                HudModule(ui, HudMod.quad[0], true, Modifier.weight(1f).fillMaxHeight()); HudModule(ui, HudMod.quad[1], true, Modifier.weight(1f).fillMaxHeight()) }
            Spacer(Modifier.height(1.dp))
            Row(Modifier.weight(1f).fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(1.dp)) {
                HudModule(ui, HudMod.quad[2], true, Modifier.weight(1f).fillMaxHeight()); HudModule(ui, HudMod.quad[3], true, Modifier.weight(1f).fillMaxHeight()) }
        }
    }
}

/** Верхняя строка: раскладка, выбор модуля, запись последних секунд в WAV. */
@Composable
private fun HudHeader(ui: UiState) {
    val h = ui.hud
    Row(Modifier.fillMaxWidth().height(24.dp), horizontalArrangement = Arrangement.spacedBy(2.dp), verticalAlignment = Alignment.CenterVertically) {
        Chooser(listOf("BAR", "ONE", "QUAD"), h.layout, { h.layout = it }, Modifier.weight(1.2f).fillMaxHeight(), Pal.btn)
        if (h.layout == 1) Chooser(listOf("SPEC", "SGRAM", "WAVE", "LOUD", "STEREO", "SCOPE", "VU"), h.sel, { h.sel = it }, Modifier.weight(4f).fillMaxHeight(), Pal.btn)
        else Spacer(Modifier.weight(4f))
        Chooser(listOf("REC off", "REC 10s", "REC 60s"), h.recMode, { h.setRec(it) }, Modifier.weight(2.2f).fillMaxHeight(), Pal.btn)
        Btn("SAVE WAV", false, Modifier.weight(1.3f).fillMaxHeight()) {
            if (h.recMode == 0) ui.message = "Turn REC on first, then SAVE WAV keeps the last seconds"
            else {
                val dir = ui.ctx.getExternalFilesDir(android.os.Environment.DIRECTORY_MUSIC) ?: ui.ctx.filesDir
                val f = java.io.File(dir, "TreeDAW_capture_" + System.currentTimeMillis() / 1000 + ".wav")
                val n = Native.metersSave(f.absolutePath, if (h.recMode == 1) 10f else 60f)
                ui.message = if (n > 0) "Saved " + String.format("%.1f", n / 48000f) + " s: " + f.absolutePath else "Nothing captured yet"
            }
        }
    }
}

/** Вторая строка в режиме ONE: настройки выбранного модуля. */
@Composable
private fun HudSettings(ui: UiState) {
    val h = ui.hud
    val pick = rememberLauncherForActivityResult(ActivityResultContracts.OpenDocument()) { uri: Uri? ->
        if (uri != null) ui.scope.launch {
            val d = withContext(Dispatchers.IO) { AudioDecoder.decode(ui.ctx, uri, 120) }
            if (d == null || d.frames < 8192) { ui.message = "Cannot use this file as a reference"; return@launch }
            val mono = withContext(Dispatchers.Default) { FloatArray(d.frames) { i -> var s = 0f; for (c in 0 until d.channels) s += d.data[i * d.channels + c]; s / d.channels } }
            val ok = withContext(Dispatchers.Default) { Native.metersTargetPcm(mono, mono.size, d.rate.toFloat()) }
            h.hasTarget = ok; ui.message = if (ok) "Reference curve: " + d.name else "Reference too short"
        }
    }
    Row(Modifier.fillMaxWidth().height(22.dp), horizontalArrangement = Arrangement.spacedBy(2.dp), verticalAlignment = Alignment.CenterVertically) {
        when (h.sel) {
            HudMod.SPECTRUM -> {
                Chooser(listOf("L+R", "L", "R", "M", "S"), h.specChannel, { h.specChannel = it }, Modifier.weight(3f).fillMaxHeight(), Pal.btn)
                Chooser(listOf("0", "3", "4.5", "6 dB/oct"), h.slopeIdx, { h.slopeIdx = it }, Modifier.weight(3f).fillMaxHeight(), Pal.btn)
                Btn("PEAK x", false, Modifier.weight(1f).fillMaxHeight()) { h.clearPeakHold() }
                Btn("REF snap", h.hasTarget, Modifier.weight(1.3f).fillMaxHeight()) { h.hasTarget = Native.metersTargetFromAverage(); if (!h.hasTarget) ui.message = "Play something for a few seconds first" }
                Btn("REF file", false, Modifier.weight(1.3f).fillMaxHeight()) { pick.launch(arrayOf("audio/*")) }
                Btn("REF x", false, Modifier.weight(1f).fillMaxHeight()) { Native.metersTargetClear(); h.hasTarget = false }
                Btn("AVG x", false, Modifier.weight(1f).fillMaxHeight()) { Native.metersResetAverage() }
            }
            HudMod.WAVE -> { Text("History", color = HPal.dim, fontSize = 10.sp, modifier = Modifier.padding(start = 4.dp))
                Chooser(listOf("5 s", "10 s", "20 s"), h.waveSpeed, { h.waveSpeed = it }, Modifier.weight(3f).fillMaxHeight(), Pal.btn); Spacer(Modifier.weight(6f)) }
            HudMod.STEREO -> { Chooser(listOf("Scaled", "Linear", "Lissajous"), h.vecMode, { h.vecMode = it }, Modifier.weight(4f).fillMaxHeight(), Pal.btn); Spacer(Modifier.weight(5f)) }
            HudMod.SCOPE -> { Btn("PITCH TRACK", h.scopeTrack, Modifier.weight(2f).fillMaxHeight()) { h.scopeTrack = !h.scopeTrack }
                Chooser(listOf("1 per", "2 per", "4 per"), h.scopePeriods, { h.scopePeriods = it }, Modifier.weight(3f).fillMaxHeight(), Pal.btn); Spacer(Modifier.weight(4f)) }
            HudMod.LOUD -> { Btn("RESET", false, Modifier.weight(1.5f).fillMaxHeight()) { Native.analyzerReset() }; Spacer(Modifier.weight(7f)) }
            else -> Spacer(Modifier.weight(1f))
        }
    }
}

@Composable
private fun HudModule(ui: UiState, m: Int, detail: Boolean, modifier: Modifier) {
    val h = ui.hud; ui.tick
    Box(modifier.background(Color(0xFF050505))) {
        if (m == HudMod.LOUD) { LoudView(h, detail); return@Box }
        Canvas(Modifier.fillMaxSize()) { ui.tick
            when (m) {
                HudMod.SPECTRUM -> drawSpectrum(h)
                HudMod.SPECTROGRAM -> drawSpectrogram(h)
                HudMod.WAVE -> drawWave(h)
                HudMod.STEREO -> drawStereo(h, detail)
                HudMod.SCOPE -> drawScope(h)
                HudMod.VU -> drawVu(h)
            }
        }
        if (m == HudMod.SPECTRUM) Text(h.peakText, color = Color.White, fontSize = 11.sp, maxLines = 1, modifier = Modifier.align(Alignment.TopEnd).padding(end = 4.dp))
        if (m == HudMod.SCOPE && detail) Text(if (h.scopeInfo[0] > 0f) String.format("%.1f Hz  %s   %.1f ms", h.scopeInfo[0], h.noteOf(h.scopeInfo[0]), h.scopeInfo[1] * 1000f) else String.format("no pitch   %.1f ms", h.scopeInfo[1] * 1000f),
            color = Color.White, fontSize = 11.sp, modifier = Modifier.align(Alignment.TopEnd).padding(end = 4.dp))
        if (m == HudMod.STEREO && detail) Text(String.format("corr %+.2f   bal %+.0f%%   width %.0f%%", h.stats[8], h.stats[9] * 100f, h.stats[10] * 100f), color = Color.White, fontSize = 11.sp, modifier = Modifier.align(Alignment.TopStart).padding(start = 4.dp))
        if (detail) Text(HudMod.names[m], color = HPal.dim, fontSize = 9.sp, modifier = Modifier.align(Alignment.BottomStart).padding(start = 3.dp))
    }
}

/** Громкость: в полосе — пик-метры и число momentary; в детальном виде — все показания. */
@Composable
private fun BoxScope.LoudView(h: HudState, detail: Boolean) {
    val s = h.stats
    Canvas(Modifier.fillMaxSize()) { drawLevels(s, detail) }
    if (!detail) {
        Text(fmtL(s[0]) + "LUFS", color = if (s[3] > -1f) HPal.red else Color.White, fontSize = 11.sp, modifier = Modifier.align(Alignment.Center).background(Color(0xFF2A2A2A)).padding(horizontal = 3.dp))
    } else {
        Column(Modifier.align(Alignment.CenterEnd).padding(end = 6.dp)) {
            Text("M  " + fmtL(s[0]) + " LUFS", color = Color.White, fontSize = 12.sp)
            Text("S  " + fmtL(s[1]) + " LUFS", color = Color.White, fontSize = 12.sp)
            Text("I  " + fmtL(s[2]) + " LUFS", color = HPal.orange, fontSize = 12.sp)
            Text("LRA " + String.format("%.1f", s[11]) + " LU", color = Color.White, fontSize = 11.sp)
            Text("PLR " + String.format("%.1f", s[12]) + " dB", color = Color.White, fontSize = 11.sp)
            Text("TP  " + fmtL(s[3]) + " dBTP", color = if (s[3] > -1f) HPal.red else Color.White, fontSize = 11.sp)
            Text("Crest " + String.format("%.1f", s[13]) + " dB", color = HPal.dim, fontSize = 10.sp)
        }
    }
}

private fun dbPos(db: Float) = ((db + 60f) / 60f).coerceIn(0f, 1f)

private fun DrawScope.drawLevels(s: FloatArray, detail: Boolean) {
    val w = size.width; val ht = size.height; val bw = if (detail) 14f else w * 0.16f
    // слева направо: пик L, пик R, RMS L, RMS R
    val vals = floatArrayOf(s[4], s[5], s[6], s[7]); val holds = floatArrayOf(s[14], s[15], s[14], s[15])
    val count = if (detail) 4 else 2
    for (c in 0 until count) {
        val p = dbPos(vals[c]); val x = w * 0.05f + c * (bw + 2f) + (if (c >= 2) 6f else 0f)
        drawRect(Color(0xFF1A1A1A), Offset(x, 0f), Size(bw, ht))
        val col = if (c >= 2) HPal.blue else if (p > 0.97f) HPal.red else if (p > 0.85f) HPal.yellow else HPal.green
        drawRect(col, Offset(x, ht * (1f - p)), Size(bw, ht * p))
        if (c < 2) { val hp = dbPos(holds[c]); drawLine(Color.White, Offset(x, ht * (1f - hp)), Offset(x + bw, ht * (1f - hp)), 1.5f) }
    }
    val sx = w * 0.05f + count * (bw + 2f) + 8f
    for (db in intArrayOf(0, -6, -12, -24, -36, -48)) { val y = ht * (1f - dbPos(db.toFloat())); drawLine(HPal.dim, Offset(sx, y), Offset(sx + 5f, y), 1f) }
}

private fun DrawScope.drawSpectrum(h: HudState) {
    val w = size.width; val ht = size.height; val n = h.NB; val s = h.spec
    fun yOf(db: Float) = ht * (1f - ((db + 80f) / 90f).coerceIn(0f, 1f))
    for (db in intArrayOf(-60, -40, -20, 0)) drawLine(HPal.line.copy(alpha = 0.4f), Offset(0f, yOf(db.toFloat())), Offset(w, yOf(db.toFloat())), 1f)
    for (f in doubleArrayOf(100.0, 1000.0, 10000.0)) { val xx = (ln(f / 20.0) / ln(1000.0) * w).toFloat(); drawLine(HPal.line, Offset(xx, 0f), Offset(xx, ht), 1f) }
    val fill = Path(); val line = Path(); val hold = Path()
    fill.moveTo(0f, ht)
    for (i in 0 until n) { val x = (i + 0.5f) / n * w; val y = yOf(s[i]); fill.lineTo(x, y); if (i == 0) line.moveTo(x, y) else line.lineTo(x, y)
        val yp = yOf(s[n + i]); if (i == 0) hold.moveTo(x, yp) else hold.lineTo(x, yp) }
    fill.lineTo(w, ht); fill.close()
    drawPath(fill, HPal.orange.copy(alpha = 0.18f)); drawPath(hold, Color.White.copy(alpha = 0.35f), style = Stroke(1f)); drawPath(line, HPal.orange, style = Stroke(1.5f))
    if (s[3 * n + 4] > 0.5f) {   // целевая кривая: форма из файла/снимка, сдвинута к среднему уровню текущего спектра
        var m = 0f; var c = 0; for (i in 0 until n) if (s[i] > -100f) { m += s[i]; c++ }; val off = if (c > 0) m / c else -40f
        val tp = Path(); for (i in 0 until n) { val x = (i + 0.5f) / n * w; val y = yOf(s[2 * n + i] + off); if (i == 0) tp.moveTo(x, y) else tp.lineTo(x, y) }
        drawPath(tp, HPal.yellow, style = Stroke(1.5f))
    }
}

private fun DrawScope.drawSpectrogram(h: HudState) {
    val cw = size.width / h.SG_COLS; val rh = size.height / h.SG_ROWS
    for (c in 0 until h.SG_COLS) { val col = h.sgColumn(c)
        for (r in 0 until h.SG_ROWS) { val v = col[r]; if (v < 0.08f) continue
            val color = if (v < 0.5f) Color(0f, v * 1.6f, v * 2f, 1f) else Color(((v - 0.5f) * 2f).coerceIn(0f, 1f), (0.8f + (v - 0.5f) * 0.4f).coerceIn(0f, 1f), (1f - (v - 0.5f)).coerceIn(0f, 1f), 1f)
            drawRect(color, Offset(c * cw, size.height - (r + 1) * rh), Size(cw + 0.5f, rh + 0.5f)) } }
}

/** Waveform: min/max по времени, цвет = смесь трёх полос (низ красный, середина зелёный, верх синий). */
private fun DrawScope.drawWave(h: HudState) {
    val w = size.width; val ht = size.height; val n = h.waveN; if (n < 2) return
    val px = max(1, w.toInt() / 2); val per = max(1f, n / px.toFloat()); val total = h.waveCols[h.waveSpeed]; val first = total - n
    drawLine(HPal.line, Offset(0f, ht / 2), Offset(w, ht / 2), 1f)
    for (x in 0 until px) {
        val a = (x * per).toInt(); val b = min(n, ((x + 1) * per).toInt() + 1)
        var mn = 0f; var mx = 0f; var lo = 0f; var md = 0f; var hi = 0f
        for (i in a until b) { val o = i * 5; mn = min(mn, h.wave[o]); mx = max(mx, h.wave[o + 1]); lo = max(lo, h.wave[o + 2]); md = max(md, h.wave[o + 3]); hi = max(hi, h.wave[o + 4]) }
        val top = max(lo, max(md, hi)); if (top < 1e-5f) continue
        val col = Color((lo / top).coerceIn(0f, 1f) * 0.9f + 0.1f, (md / top).coerceIn(0f, 1f) * 0.9f + 0.1f, (hi / top).coerceIn(0f, 1f) * 0.9f + 0.1f)
        val xx = (first + a).toFloat() / total * w
        drawRect(col, Offset(xx, ht / 2 - mx.coerceIn(0f, 1f) * ht * 0.48f), Size(2.2f, max(1.5f, (mx - mn).coerceIn(0f, 2f) * ht * 0.48f)))
    }
}

private fun DrawScope.drawScope(h: HudState) {
    val w = size.width; val ht = size.height; val n = h.SC
    drawLine(HPal.line, Offset(0f, ht / 2), Offset(w, ht / 2), 1f)
    val pl = Path(); val pr = Path()
    for (i in 0 until n) { val x = w * i / (n - 1f); val yl = ht / 2 - h.scopeBuf[i] * ht * 0.45f; val yr = ht / 2 - h.scopeBuf[n + i] * ht * 0.45f
        if (i == 0) { pl.moveTo(x, yl); pr.moveTo(x, yr) } else { pl.lineTo(x, yl); pr.lineTo(x, yr) } }
    drawPath(pl, HPal.orange, style = Stroke(1.5f)); drawPath(pr, HPal.green.copy(alpha = 0.7f), style = Stroke(1f))
}

/** Стереометр: точки окрашены по доминирующей полосе (низ - красный, середина - зелёный, верх - синий). */
private fun DrawScope.drawStereo(h: HudState, detail: Boolean) {
    val bar = if (detail) 10f else 0f
    val cx = size.width / 2; val cy = (size.height - bar) / 2; val rad = min(cx, cy) * 0.92f
    drawCircle(HPal.line, rad, Offset(cx, cy), style = Stroke(1f)); drawLine(HPal.line, Offset(cx, cy - rad), Offset(cx, cy + rad), 1f); drawLine(HPal.line, Offset(cx - rad, cy), Offset(cx + rad, cy), 1f)
    for (i in 0 until h.VN) {
        val c = when (h.vb[i].toInt()) { 0 -> HPal.red; 1 -> HPal.green; else -> HPal.blue }
        drawCircle(c.copy(alpha = 0.55f), 1.5f, Offset(cx + h.vx[i] * rad, cy - h.vy[i] * rad))
    }
    if (detail) {   // корреляция -1..+1
        val y = size.height - bar / 2; val x0 = size.width * 0.1f; val x1 = size.width * 0.9f; val mid = (x0 + x1) / 2; val c = h.stats[8].coerceIn(-1f, 1f)
        drawLine(HPal.line, Offset(x0, y), Offset(x1, y), 2f); drawLine(HPal.dim, Offset(mid, y - 4f), Offset(mid, y + 4f), 1f)
        drawRect(if (c < 0f) HPal.red else HPal.green, Offset(min(mid, mid + c * (x1 - x0) / 2), y - 3f), Size(abs(c) * (x1 - x0) / 2, 6f))
    }
}

/** Стрелочный VU (0 VU = -18 dBFS RMS). */
private fun DrawScope.drawVu(h: HudState) {
    val cx = size.width / 2; val cy = size.height * 0.92f; val rad = min(cx * 0.95f, size.height * 0.85f)
    for (i in 0..10) { val a = Math.toRadians(225.0 - i * 13.5); val t = if (i >= 7) HPal.red else HPal.dim
        drawLine(t, Offset(cx + (rad * 0.85f * cos(a)).toFloat(), cy - (rad * 0.85f * sin(a)).toFloat()), Offset(cx + (rad * cos(a)).toFloat(), cy - (rad * sin(a)).toFloat()), 1.5f) }
    val pos = ((h.vuDb + 3f + 38f) / 38f).coerceIn(0f, 1.1f)
    val ang = Math.toRadians(225.0 - pos * 135.0)
    drawLine(HPal.yellow, Offset(cx, cy), Offset(cx + (rad * 0.95f * cos(ang)).toFloat(), cy - (rad * 0.95f * sin(ang)).toFloat()), 2.5f)
    drawCircle(HPal.panel2, 4f, Offset(cx, cy))
}
