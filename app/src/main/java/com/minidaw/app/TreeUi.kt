package com.minidaw.app

import androidx.compose.foundation.*
import androidx.compose.foundation.gestures.detectTapGestures
import androidx.compose.foundation.layout.*
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.Text
import androidx.compose.runtime.*
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import org.json.JSONArray
import org.json.JSONObject
import kotlin.math.ceil
import kotlin.math.max

// ===================================================================== Tree Arrangement (состояние UI)
const val SF_FILL = 1
const val SF_ONESHOT = 2

/** Узел дерева секций. id - индекс слота в движке (0..63). */
class SecUi(val id: Int) {
    var name by mutableStateOf("Section")
    var parent by mutableIntStateOf(-1)
    var variantOf by mutableIntStateOf(-1)
    var flags by mutableIntStateOf(0)
    var tempo by mutableFloatStateOf(1f)
    var len by mutableFloatStateOf(16f)
    val places = mutableStateListOf<Place>()
    var repeats by mutableIntStateOf(0)             // 0 = бесконечно; иначе после стольких проходов решается переход
    var nextChance by mutableFloatStateOf(0f)       // вероятность перехода в случайную дочернюю ветку (у листа - возврат к родителю)
    val macros = mutableStateListOf<MacroUi>()
}

/** Макро при входе в секцию: плавно (glide) ведёт параметр дорожки. param: 0 Volume, 2 Send A, 3 Send B, 10 Filter cutoff. */
class MacroUi(var track: Int, param: Int, value: Float, glide: Float) {
    var param by mutableIntStateOf(param)
    var value by mutableFloatStateOf(value); var glide by mutableFloatStateOf(glide)
}
val MACRO_PARAMS = intArrayOf(10, 2, 3, 0)
val MACRO_NAMES = listOf("Filter", "Send A", "Send B", "Volume")

class TreeState {
    val nodes = mutableStateListOf<SecUi>()
    var on by mutableStateOf(false)
    var sel by mutableIntStateOf(-1)
    var cur by mutableIntStateOf(-1); var ov by mutableIntStateOf(-1); var pend by mutableIntStateOf(-1); var phase by mutableFloatStateOf(0f)
    val st = FloatArray(4)
    fun byId(id: Int): SecUi? = nodes.firstOrNull { it.id == id }
    fun depth(n: SecUi): Int { var d = 0; var p = byId(n.parent); while (p != null && d < 16) { d++; p = byId(p.parent) }; return d }
    /** Узлы в порядке обхода дерева (родитель, затем дети по id). */
    fun ordered(): List<SecUi> {
        val out = ArrayList<SecUi>(); val seen = HashSet<Int>()
        fun add(n: SecUi) { if (!seen.add(n.id)) return; out.add(n); nodes.filter { it.parent == n.id }.sortedBy { it.id }.forEach { add(it) } }
        nodes.filter { byId(it.parent) == null }.sortedBy { it.id }.forEach { add(it) }
        nodes.forEach { if (it.id !in seen) add(it) }
        return out
    }
    fun freeId(): Int { for (i in 0 until 64) if (nodes.none { it.id == i }) return i; return -1 }
}

fun UiState.treePush() {
    val maxId = tree.nodes.maxOfOrNull { it.id } ?: -1; val count = maxId + 1
    val d = FloatArray(max(1, count) * Native.SEC_ROW)
    for (n in tree.nodes) {
        val o = n.id * Native.SEC_ROW; val pl = n.places.take(48)
        d[o] = 1f; d[o + 1] = n.parent.toFloat(); d[o + 2] = n.variantOf.toFloat(); d[o + 3] = n.flags.toFloat(); d[o + 4] = n.tempo; d[o + 5] = n.len; d[o + 6] = pl.size.toFloat()
        d[o + 7] = n.repeats.toFloat(); d[o + 8] = n.nextChance; val mc = n.macros.take(4); d[o + 9] = mc.size.toFloat()
        mc.forEachIndexed { i, m -> val q = o + 10 + i * 4; d[q] = m.track.toFloat(); d[q + 1] = m.param.toFloat(); d[q + 2] = m.value; d[q + 3] = m.glide }
        pl.forEachIndexed { i, p -> val q = o + 26 + i * 4; d[q] = p.track.toFloat(); d[q + 1] = p.scene.toFloat(); d[q + 2] = p.start; d[q + 3] = p.len }
    }
    Native.setSections(d, count)
}

fun UiState.treeSetOn(v: Boolean) {
    tree.on = v
    if (v) { arr.on = false; arr.recording = false; Native.c(Native.OP_ARR_ON, 0); treePush(); Native.sectionCmd(0, 1, (System.currentTimeMillis() and 0x7fffffffL).toInt() + 1) } else Native.sectionCmd(0, 0, 0)
}

fun UiState.treePoll() {
    if (!tree.on) return
    Native.sectionState(tree.st)
    val c = tree.st[0].toInt(); val o = tree.st[1].toInt(); val p = tree.st[2].toInt()
    if (tree.cur != c) tree.cur = c; if (tree.ov != o) tree.ov = o; if (tree.pend != p) tree.pend = p; tree.phase = tree.st[3]
}

fun UiState.treeNewNode(parent: Int, variantOf: Int, flags: Int, name: String, len: Float, copyFrom: SecUi? = null): SecUi? {
    val id = tree.freeId(); if (id < 0) { message = "Tree is full (64 nodes)"; return null }
    val n = SecUi(id); n.name = name; n.parent = parent; n.variantOf = variantOf; n.flags = flags; n.len = len
    if (copyFrom != null) { n.tempo = copyFrom.tempo; n.len = copyFrom.len; copyFrom.places.forEach { n.places.add(Place(it.track, it.scene, it.start, it.len)) }; n.repeats = copyFrom.repeats; n.nextChance = copyFrom.nextChance; copyFrom.macros.forEach { n.macros.add(MacroUi(it.track, it.param, it.value, it.glide)) } }
    tree.nodes.add(n); tree.sel = id; treePush(); return n
}

fun UiState.treeDelete(n: SecUi) {
    val keep = n.parent
    tree.nodes.filter { it.parent == n.id }.forEach { it.parent = keep }
    tree.nodes.filter { it.variantOf == n.id }.forEach { it.variantOf = -1 }
    tree.nodes.remove(n); if (tree.sel == n.id) tree.sel = -1; treePush()
}

/** Захват играющей сцены Session в новый узел: по одному размещению на каждую играющую дорожку. */
fun UiState.treeCapture() {
    val pl = ArrayList<Place>(); var mx = 0f
    for (t in tracks) { if (t.isGroup || t.playing < 0) continue; val l = t.clips[t.playing].lenBeats; if (l <= 0f) continue; pl.add(Place(t.id, t.playing, 0f, l)); mx = max(mx, l) }
    if (pl.isEmpty()) { message = "Nothing is playing in Session - launch a scene first"; return }
    val len = max(4f, ceil(mx / 4f) * 4f); for (p in pl) p.len = len
    val n = treeNewNode(tree.sel, -1, 0, "Capture " + (tree.nodes.size + 1), len) ?: return
    pl.forEach { n.places.add(it) }; treePush(); message = "Captured " + pl.size + " clips into " + n.name
}

fun UiState.treeToJson(): JSONArray {
    val a = JSONArray()
    for (n in tree.nodes) {
        val o = JSONObject(); o.put("id", n.id); o.put("name", n.name); o.put("parent", n.parent); o.put("variantOf", n.variantOf); o.put("flags", n.flags); o.put("tempo", n.tempo.toDouble()); o.put("len", n.len.toDouble())
        val pa = JSONArray(); n.places.forEach { pa.put(JSONArray().put(it.track).put(it.scene).put(it.start.toDouble()).put(it.len.toDouble())) }
        o.put("places", pa); o.put("repeats", n.repeats); o.put("nextChance", n.nextChance.toDouble())
        val ma = JSONArray(); n.macros.forEach { ma.put(JSONArray().put(it.track).put(it.param).put(it.value.toDouble()).put(it.glide.toDouble())) }; o.put("macros", ma); a.put(o)
    }
    return a
}

fun UiState.treeFromJson(a: JSONArray?, idMap: Map<Int, Int>) {
    tree.nodes.clear(); tree.sel = -1
    if (a == null) return
    for (i in 0 until a.length()) {
        val o = a.getJSONObject(i); val id = o.optInt("id", -1); if (id < 0 || id >= 64) continue
        val n = SecUi(id); n.name = o.optString("name", "Section"); n.parent = o.optInt("parent", -1); n.variantOf = o.optInt("variantOf", -1); n.flags = o.optInt("flags", 0)
        n.tempo = o.optDouble("tempo", 1.0).toFloat(); n.len = o.optDouble("len", 16.0).toFloat()
        val pa = o.optJSONArray("places")
        if (pa != null) for (k in 0 until pa.length()) { val p = pa.getJSONArray(k); val tid = idMap[p.getInt(0)] ?: continue; n.places.add(Place(tid, p.getInt(1), p.getDouble(2).toFloat(), p.getDouble(3).toFloat())) }
        n.repeats = o.optInt("repeats", 0); n.nextChance = o.optDouble("nextChance", 0.0).toFloat()
        val ma = o.optJSONArray("macros")
        if (ma != null) for (k in 0 until ma.length()) { val m = ma.getJSONArray(k); val tid = idMap[m.getInt(0)] ?: continue; n.macros.add(MacroUi(tid, m.getInt(1), m.getDouble(2).toFloat(), m.getDouble(3).toFloat())) }
        tree.nodes.add(n)
    }
    treePush()
}

// ===================================================================== Вид TREE
@Composable
fun TreeView(ui: UiState) {
    val tr = ui.tree; ui.tick
    Column(Modifier.fillMaxSize().background(Pal.bg)) {
        Row(Modifier.fillMaxWidth().height(34.dp).background(Pal.panel).horizontalScroll(rememberScrollState()).padding(horizontal = 4.dp), verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(4.dp)) {
            Btn("TREE ▶", tr.on, Modifier.width(60.dp).height(26.dp), Pal.green) { ui.treeSetOn(!tr.on) }
            Btn("■ Stop", false, Modifier.width(48.dp).height(26.dp), Pal.red) { Native.sectionCmd(5, 0, 0) }
            Btn("Capture → Node", false, Modifier.width(104.dp).height(26.dp), Pal.orange) { ui.treeCapture() }
            Btn("+ Root", false, Modifier.width(50.dp).height(26.dp)) { ui.treeNewNode(-1, -1, 0, "Section " + (tr.nodes.size + 1), 16f) }
            val s = tr.byId(tr.sel)
            if (s != null) {
                Btn("+ Branch", false, Modifier.width(62.dp).height(26.dp)) { ui.treeNewNode(s.id, -1, 0, s.name + "." + (tr.nodes.count { it.parent == s.id } + 1), s.len) }
                Btn("+ Variant", false, Modifier.width(62.dp).height(26.dp)) { ui.treeNewNode(s.parent, s.id, 0, s.name + "'", s.len, s) }
                Btn("+ Fill", false, Modifier.width(48.dp).height(26.dp), Pal.yellow) { ui.treeNewNode(s.id, -1, SF_FILL, "Fill " + (tr.nodes.count { it.parent == s.id && it.flags and SF_FILL != 0 } + 1), 2f) }
                Btn("Delete", false, Modifier.width(48.dp).height(26.dp), Pal.red) { ui.treeDelete(s) }
            }
        }
        Row(Modifier.weight(1f).fillMaxWidth()) {
            Column(Modifier.weight(1.3f).fillMaxHeight().verticalScroll(rememberScrollState()).padding(4.dp), verticalArrangement = Arrangement.spacedBy(3.dp)) {
                if (tr.nodes.isEmpty()) Text("Empty tree. Launch a scene in SESSION, then press Capture → Node, or add a root section.\n\nLaunch = start now · Queue = switch at the end of the phrase (a child Fill plays before the change) · Branch = jump to a parallel branch on the next bar, keeping the position · hold FILL = play the fill over the main part.", color = Pal.dim, fontSize = 11.sp)
                for (n in tr.ordered()) NodeRow(ui, n)
            }
            Box(Modifier.width(1.dp).fillMaxHeight().background(Pal.line))
            NodeEditor(ui, Modifier.weight(1f).fillMaxHeight())
        }
    }
}

@Composable
private fun NodeRow(ui: UiState, n: SecUi) {
    val tr = ui.tree; val depth = tr.depth(n)
    val isCur = tr.cur == n.id; val isOv = tr.ov == n.id; val isPend = tr.pend == n.id
    val border = if (isOv) Pal.yellow else if (isCur) Pal.orange else if (isPend) Pal.green else if (tr.sel == n.id) Pal.text else Pal.line
    Row(Modifier.fillMaxWidth().padding(start = (depth * 14).dp).height(34.dp).clip(RoundedCornerShape(3.dp)).background(Pal.panel2).border(1.dp, border, RoundedCornerShape(3.dp)).clickable { tr.sel = n.id }.padding(horizontal = 4.dp),
        verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(3.dp)) {
        Box(Modifier.width(6.dp).fillMaxHeight().padding(vertical = 3.dp).background(if (isOv) Pal.yellow else if (isCur) Pal.orange else if (isPend) Pal.green else Pal.btn))
        Column(Modifier.weight(1f)) {
            Text(n.name, color = Pal.text, fontSize = 11.sp, maxLines = 1, overflow = TextOverflow.Ellipsis)
            val tags = StringBuilder(); if (n.flags and SF_FILL != 0) tags.append("FILL "); if (n.flags and SF_ONESHOT != 0) tags.append("ONE-SHOT "); if (n.variantOf >= 0) tags.append("var of " + (tr.byId(n.variantOf)?.name ?: "?") + " ")
            tags.append(String.format("%.0f beats", n.len)); if (n.tempo != 1f) tags.append(String.format(" x%.2f", n.tempo)); if (isCur || isOv) tags.append(String.format("  @ %.1f", tr.phase))
            Text(tags.toString(), color = Pal.dim, fontSize = 8.sp, maxLines = 1, overflow = TextOverflow.Ellipsis)
        }
        Btn("▶", false, Modifier.width(26.dp).height(24.dp), Pal.green) { tr.sel = n.id; Native.sectionCmd(1, n.id, 0) }
        Btn("Q", false, Modifier.width(24.dp).height(24.dp), Pal.blue) { tr.sel = n.id; Native.sectionCmd(2, n.id, 0) }
        Btn("⇄", false, Modifier.width(24.dp).height(24.dp), Pal.blue) { tr.sel = n.id; Native.sectionCmd(3, n.id, 0) }
        // FILL: пока палец на кнопке - сбивка играет поверх основной партии
        Box(Modifier.width(34.dp).height(24.dp).clip(RoundedCornerShape(2.dp)).background(if (isOv) Pal.yellow else Pal.btn)
            .pointerInput(n.id) { detectTapGestures(onPress = { tr.sel = n.id; Native.sectionCmd(4, n.id, 1); tryAwaitRelease(); Native.sectionCmd(4, n.id, 0) }) }, contentAlignment = Alignment.Center) {
            Text("FILL", fontSize = 10.sp, color = if (isOv) Color.Black else Pal.text, maxLines = 1)
        }
    }
}

@Composable
private fun NodeEditor(ui: UiState, modifier: Modifier) {
    val tr = ui.tree; val n = tr.byId(tr.sel)
    Column(modifier.verticalScroll(rememberScrollState()).padding(4.dp), verticalArrangement = Arrangement.spacedBy(3.dp)) {
        if (n == null) { Text("Select a section to edit it.", color = Pal.dim, fontSize = 11.sp); return@Column }
        Text(n.name, color = Pal.orange, fontSize = 12.sp)
        Row(horizontalArrangement = Arrangement.spacedBy(3.dp), modifier = Modifier.fillMaxWidth().height(24.dp)) {
            Btn("FILL", n.flags and SF_FILL != 0, Modifier.weight(1f).fillMaxHeight(), Pal.yellow) { n.flags = n.flags xor SF_FILL; ui.treePush() }
            Btn("ONE-SHOT", n.flags and SF_ONESHOT != 0, Modifier.weight(1.4f).fillMaxHeight(), Pal.yellow) { n.flags = n.flags xor SF_ONESHOT; ui.treePush() }
        }
        val lens = listOf(2f, 4f, 8f, 16f, 32f, 64f)
        Text("Length (beats)", color = Pal.dim, fontSize = 9.sp)
        Chooser(lens.map { it.toInt().toString() }, lens.indexOfFirst { it == n.len }.let { if (it < 0) 3 else it }, { n.len = lens[it]; ui.treePush() }, Modifier.fillMaxWidth().height(24.dp))
        val tempos = listOf(0.5f, 0.75f, 1f, 1.25f, 1.5f, 2f)
        Text("Tempo scale", color = Pal.dim, fontSize = 9.sp)
        Chooser(tempos.map { "x$it" }, tempos.indexOfFirst { it == n.tempo }.let { if (it < 0) 2 else it }, { n.tempo = tempos[it]; ui.treePush() }, Modifier.fillMaxWidth().height(24.dp))
        val reps = listOf(0, 1, 2, 4, 8, 16)
        Text(L("Повторы до перехода (∞ = вручную)", "Repeats before moving on (∞ = manual)"), color = Pal.dim, fontSize = 9.sp)
        Chooser(reps.map { if (it == 0) "∞" else it.toString() }, reps.indexOf(n.repeats).let { if (it < 0) 0 else it }, { n.repeats = reps[it]; ui.treePush() }, Modifier.fillMaxWidth().height(24.dp))
        val chances = listOf(0f, 0.25f, 0.5f, 0.75f, 1f)
        Text(L("Шанс перехода (в дочернюю ветку; у листа - к родителю)", "Chance to move on (to a child branch; a leaf returns to its parent)"), color = Pal.dim, fontSize = 9.sp)
        Chooser(chances.map { (it * 100).toInt().toString() + "%" }, chances.indexOfFirst { it == n.nextChance }.let { if (it < 0) 0 else it }, { n.nextChance = chances[it]; ui.treePush() }, Modifier.fillMaxWidth().height(24.dp))
        Text(L("Макро при входе (плавный переход)", "Macros on entry (glide)"), color = Pal.dim, fontSize = 9.sp)
        for (m in n.macros.toList()) {
            val tn = ui.track(m.track)?.name ?: "?"; val gl = listOf(0f, 2f, 4f, 8f, 16f)
            Column(Modifier.fillMaxWidth().background(Pal.panel2).padding(2.dp), verticalArrangement = Arrangement.spacedBy(2.dp)) {
                Row(Modifier.fillMaxWidth().height(22.dp), horizontalArrangement = Arrangement.spacedBy(2.dp), verticalAlignment = Alignment.CenterVertically) {
                    Text(tn, color = Pal.text, fontSize = 9.sp, maxLines = 1, modifier = Modifier.weight(1f))
                    Chooser(MACRO_NAMES, MACRO_PARAMS.indexOf(m.param).let { if (it < 0) 0 else it }, { m.param = MACRO_PARAMS[it]; ui.treePush() }, Modifier.weight(2.2f).fillMaxHeight())
                    Btn("×", false, Modifier.width(20.dp).fillMaxHeight(), Pal.red) { n.macros.remove(m); ui.treePush() }
                }
                ParamRow("Target", m.value, (m.value * 100).toInt().toString() + "%", { m.value = it; ui.treePush() }, Pal.orange)
                Chooser(gl.map { if (it == 0f) "jump" else it.toInt().toString() + " beats" }, gl.indexOfFirst { it == m.glide }.let { if (it < 0) 0 else it }, { m.glide = gl[it]; ui.treePush() }, Modifier.fillMaxWidth().height(22.dp))
            }
        }
        Btn("+ Macro (selected track)", false, Modifier.fillMaxWidth().height(24.dp), Pal.orange) {
            val tr0 = ui.selectedTrack
            if (tr0 == null || tr0.isGroup) ui.message = L("Выберите дорожку в SESSION", "Select a track in SESSION first")
            else if (n.macros.size >= 4) ui.message = L("Не больше 4 макро на секцию", "At most 4 macros per section")
            else { n.macros.add(MacroUi(tr0.id, 10, 0.8f, 4f)); ui.treePush() }
        }
        Text("Clips (track · scene · start · length)", color = Pal.dim, fontSize = 9.sp)
        for (p in n.places.toList()) {
            val t = ui.track(p.track)
            Row(Modifier.fillMaxWidth().height(24.dp).background(Pal.panel2), verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(2.dp)) {
                Text((t?.name ?: "?") + " · " + (p.scene + 1) + " · " + String.format("%.0f", p.start) + " · " + String.format("%.0f", p.len), color = Pal.text, fontSize = 9.sp, maxLines = 1, overflow = TextOverflow.Ellipsis, modifier = Modifier.weight(1f).padding(start = 3.dp))
                Btn("◀", false, Modifier.width(20.dp).fillMaxHeight()) { p.start = max(0f, p.start - 4f); ui.treePush() }
                Btn("▶", false, Modifier.width(20.dp).fillMaxHeight()) { p.start = p.start + 4f; ui.treePush() }
                Btn("×", false, Modifier.width(20.dp).fillMaxHeight(), Pal.red) { n.places.remove(p); ui.treePush() }
            }
        }
        Btn("+ Selected clip", false, Modifier.fillMaxWidth().height(26.dp)) {
            val t = ui.selectedTrack; val s = ui.selScene
            if (t == null || s < 0 || t.clips[s].empty) ui.message = "Select a clip in SESSION first"
            else if (n.places.size >= 48) ui.message = "Section is full (48 clips)"
            else { n.places.removeAll { it.track == t.id && it.start == 0f }; n.places.add(Place(t.id, s, 0f, n.len)); ui.treePush() }
        }
        Btn("+ Playing clips", false, Modifier.fillMaxWidth().height(26.dp)) {
            for (t in ui.tracks) { if (t.isGroup || t.playing < 0 || n.places.size >= 48) continue; n.places.removeAll { it.track == t.id && it.start == 0f }; n.places.add(Place(t.id, t.playing, 0f, n.len)) }
            ui.treePush()
        }
    }
}
