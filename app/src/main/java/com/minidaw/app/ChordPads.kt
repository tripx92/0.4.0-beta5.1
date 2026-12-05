package com.minidaw.app

import androidx.compose.foundation.background
import androidx.compose.foundation.gestures.detectTapGestures
import androidx.compose.foundation.layout.*
import androidx.compose.material3.Text
import androidx.compose.runtime.*
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp

/** Живые аккордовые пэды I-VII тональности проекта (ui.keyRoot / ui.keyScale). Нажатие держит аккорд, отпускание гасит. */
object PadsState {
    var ext by mutableIntStateOf(0)       // 0 трезвучия, 1 септаккорды, 2 нонаккорды (индексы как в Harm.extNames)
    var octave by mutableIntStateOf(0)    // сдвиг в октавах
}

private fun padTrack(ui: UiState): TrackUi? {
    val sel = ui.selectedTrack
    if (sel != null && sel.isInst && sel.instType != 4) return sel
    return ui.tracks.firstOrNull { it.isInst && !it.isGroup && it.instType != 4 }
}

@Composable
fun ChordPadsBar(ui: UiState) {
    if (!ui.showPads) return
    val lines = remember(ui.keyRoot, ui.keyScale, PadsState.ext) { val s = Native.theoryDiatonic(ui.keyRoot, ui.keyScale, PadsState.ext); if (s.isEmpty()) emptyList() else s.split("\n") }
    Row(Modifier.fillMaxWidth().height(58.dp).background(Pal.panel).padding(horizontal = 3.dp, vertical = 2.dp), horizontalArrangement = Arrangement.spacedBy(3.dp), verticalAlignment = Alignment.CenterVertically) {
        Column(Modifier.width(92.dp), verticalArrangement = Arrangement.spacedBy(2.dp)) {
            Chooser(listOf("Triad", "7th", "9th"), PadsState.ext, { PadsState.ext = it }, Modifier.fillMaxWidth().height(24.dp))
            Row(Modifier.fillMaxWidth().height(24.dp), horizontalArrangement = Arrangement.spacedBy(2.dp)) {
                Btn("Oct −", false, Modifier.weight(1f).fillMaxHeight()) { PadsState.octave = (PadsState.octave - 1).coerceAtLeast(-2) }
                Btn("Oct +", false, Modifier.weight(1f).fillMaxHeight()) { PadsState.octave = (PadsState.octave + 1).coerceAtMost(2) }
            }
        }
        if (lines.isEmpty()) Text("This scale has no 7-note chord set: pick a major/minor scale or a mode in the key bar.", color = Pal.dim, fontSize = 10.sp, modifier = Modifier.weight(1f))
        for (ln in lines) {
            val p = ln.split("|"); if (p.size < 4) continue
            val pitches = p[3].split(",").mapNotNull { it.toIntOrNull() }.map { it + 12 * PadsState.octave }.filter { it in 0..127 }
            val col = if (p[2].startsWith("T")) Pal.green else if (p[2].startsWith("S")) Pal.blue else Pal.orange
            Column(Modifier.weight(1f).fillMaxHeight().background(col).pointerInput(ln, PadsState.octave) {
                detectTapGestures(onPress = {
                    val t = padTrack(ui)
                    if (t == null) ui.message = "Add a +MIDI track with a synth to play chords"
                    else { for (n in pitches) Native.c(Native.OP_NOTE_ON, t.id, n, 100); tryAwaitRelease(); for (n in pitches) Native.c(Native.OP_NOTE_OFF, t.id, n, 0) }
                })
            }, horizontalAlignment = Alignment.CenterHorizontally, verticalArrangement = Arrangement.Center) {
                Text(p[1], fontSize = 13.sp, color = Color.Black, maxLines = 1)
                Text(p[0], fontSize = 10.sp, color = Color.Black, maxLines = 1)
                Text(p[2], fontSize = 8.sp, color = Color.Black, maxLines = 1)
            }
        }
    }
}
