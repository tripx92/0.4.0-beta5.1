package com.minidaw.app

import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.layout.*
import androidx.compose.material3.Text
import androidx.compose.runtime.*
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import kotlinx.coroutines.delay

/** Режим подсказок ("?"): нажатие на кнопку или ручку ничего не меняет, а показывает карточку с описанием. */
object Help {
    var on by mutableStateOf(false)
    var card by mutableStateOf<String?>(null)
    private var stamp by mutableIntStateOf(0)
    val version get() = stamp

    /** key -> (RU, EN) */
    private val dict: Map<String, Pair<String, String>> = mapOf(
        "☰" to ("Меню проекта: новая сессия, демо, открыть/сохранить JSON, экспорт WAV, язык подсказок." to "Project menu: new project, demo, open/save JSON, export WAV, hint language."),
        "Tap" to ("TAP: темп считается по среднему интервалу последних нажатий. Диапазон 20-300 BPM." to "TAP: tempo is set from the average interval of the last taps. Range 20-300 BPM."),
        "♩" to ("Метроном (Click): акцентированный клик на каждую долю. Включается только для прослушивания, в экспорт не попадает." to "Metronome (Click): accented click on every beat. For monitoring only, it is not rendered into exports."),
        "■" to ("Stop: остановка транспорта. Двойное нажатие возвращает на 1.1.1." to "Stop: halts the transport. Press twice to return to 1.1.1."),
        "●" to ("Запись: в верхней панели - Global Record (запись действий в Arrangement); на дорожке - Arm (готовность записи с микрофона / входа)." to "Record: in the top bar - Global Record (captures your actions into the Arrangement); on a track - Arm (ready to record from the mic / input)."),
        "ALT" to ("ALT-запуск: клип стартует в режиме Synced (с текущей фазы такта) и не сбивает сетку других дорожек." to "ALT launch: the clip starts Synced (from the current bar phase) without disturbing the grid of other tracks."),
        "Capture" to ("Capture: сохранить играющие клипы в новую сцену." to "Capture: store the clips that are playing into a new scene."),
        "Stop All" to ("Остановить все клипы (по текущему квантованию)." to "Stop all clips (at the current quantization)."),
        "Limiter" to ("Master Limiter: защита от цифрового клиппинга на выходе. Включён - громкость не превысит 0 dBFS." to "Master Limiter: protects the output from digital clipping. When on, the level never exceeds 0 dBFS."),
        "A" to ("Crossfader Assign A: дорожка слышна, когда кроссфейдер смещён к A. Для Send - это Return A (Reverb)." to "Crossfader Assign A: the track is heard when the crossfader leans to A. For Sends this is Return A (Reverb)."),
        "–" to ("Crossfader Assign: дорожка вне кроссфейдера (звучит всегда)." to "Crossfader Assign: the track is not affected by the crossfader (always audible)."),
        "B" to ("Crossfader Assign B: дорожка слышна, когда кроссфейдер смещён к B. Для Send - это Return B (Delay)." to "Crossfader Assign B: the track is heard when the crossfader leans to B. For Sends this is Return B (Delay)."),
        "S" to ("Solo: слушать только эту дорожку. Диапазон: вкл / выкл." to "Solo: listen to this track only. Range: on / off."),
        "In" to ("Monitor In: вход (микрофон) всегда слышен на этой дорожке. Осторожно: возможна обратная связь с динамиком." to "Monitor In: the input (mic) is always audible on this track. Careful: speaker feedback is possible."),
        "Auto" to ("Monitor Auto: вход слышен только когда дорожка вооружена (Arm)." to "Monitor Auto: the input is audible only while the track is armed."),
        "Off" to ("Monitor Off: вход не слышен. Запись при этом работает." to "Monitor Off: the input is silent. Recording still works."),
        "Files…" to ("Выбрать аудиофайлы через системный проводник (Downloads, SD). Затем ▶ - прослушать, Load - в выбранный слот." to "Pick audio files with the system file picker (Downloads, SD). Then ▶ to audition and Load to put one into the selected slot."),
        "Folder…" to ("Открыть папку целиком и ходить по подпапкам." to "Open a whole folder and browse its subfolders."),
        "+Audio" to ("Добавить аудио-дорожку (до 128)." to "Add an audio track (up to 128)."),
        "+MIDI" to ("Добавить MIDI/инструментальную дорожку." to "Add a MIDI / instrument track."),
        "+Group" to ("Добавить групповую дорожку." to "Add a group track."),
        "+ scene" to ("Добавить сцену (сцен может быть до 128)." to "Add a scene (up to 128 scenes)."),
        "SES" to ("Вид SESSION: сетка клипов." to "SESSION view: the clip grid."),
        "ARR" to ("Вид ARRANGE: линейная аранжировка и автоматизация." to "ARRANGE view: linear arrangement and automation."),
        "CLP" to ("Вид CLIP/WARP: волна клипа, маркеры, Warp." to "CLIP/WARP view: clip waveform, markers, Warp."),
        "MIX" to ("Вид MIXER: микшер, эффекты." to "MIXER view: mixer and effects."),
        "COD" to ("Вид SYNTH/CODE: инструменты и Strudel-код." to "SYNTH/CODE view: instruments and Strudel code."),
        "TRE" to ("Вид TREE: дерево секций. Секция = набор клипов с длиной; ▶ запуск сразу, Q - смена в конце фразы (перед ней играет дочерний Fill), ⇄ - прыжок на параллельную ветку на ближайшем такте с сохранением позиции, FILL - сбивка, пока держите палец." to "TREE view: the section tree. A section is a set of clips with a length; ▶ launches now, Q switches at the end of the phrase (a child Fill plays before it), ⇄ jumps to a parallel branch on the next bar keeping the position, FILL plays a fill while you hold it."),
        "PAD" to ("Аккордовые пэды I-VII тональности проекта: держите пэд - звучит аккорд на выбранной MIDI-дорожке. Triad / 7th / 9th и сдвиг по октавам." to "Chord pads I-VII of the project key: hold a pad to play the chord on the selected MIDI track. Triad / 7th / 9th and octave shift."),
        "TREE ▶" to ("Включить режим дерева секций вместо линейной аранжировки." to "Switch the playback mode to the section tree instead of the linear arrangement."),
        "Capture → Node" to ("Захватить играющие сейчас клипы Session в новый узел дерева." to "Capture the clips playing in Session into a new tree node."),
        "+ Root" to ("Новая корневая секция." to "New root section."),
        "+ Branch" to ("Дочерняя ветка выбранной секции." to "Child branch of the selected section."),
        "+ Variant" to ("Вариант выбранной секции (копия с ссылкой на оригинал), для переключения Branch." to "A variant of the selected section (a copy linked to the original), for Branch switching."),
        "+ Fill" to ("Сбивка: дочерний узел короткой длины. Играет перед сменой секции (Q) или по удержанию FILL." to "Fill: a short child node. Plays before a section change (Q) or while FILL is held."),
        "BAR" to ("Панель анализаторов в виде полосы." to "Analyzer panel as a strip."),
        "ONE" to ("Один анализатор крупно, с настройками." to "One analyzer shown large, with its settings."),
        "QUAD" to ("Четыре анализатора одновременно." to "Four analyzers at once."),
        "BRW" to ("Браузер файлов слева." to "File browser on the left."),
        "DEV" to ("Нижняя панель Info / Device." to "Bottom Info / Device panel."),
        "I/O" to ("Секция входа/выхода под сеткой." to "Input/output section under the grid."),
        "SND" to ("Показать посылы Send A / B." to "Show the Send A / B controls."),
        "XF" to ("Показать кроссфейдер." to "Show the crossfader."),
        "VOL" to ("Показать фейдеры громкости." to "Show the volume faders."),
        "TEL" to ("Телеметрия: спектр, LUFS, векторскоп. Анализаторы считаются только пока панель открыта (экономит CPU)." to "Telemetry: spectrum, LUFS, vectorscope. Analyzers run only while the panel is open (saves CPU)."),
        "\u2192 Sampler track" to ("Создаёт MIDI-дорожку с Sampler, в который передан этот аудиоклип. Slice режет клип на слайсы (клавиши от C1) и пишет MIDI-клип, который играет петлю как оригинал." to "Creates a MIDI track with a Sampler holding this audio clip. Slice cuts the clip into slices (keys from C1) and writes a MIDI clip that plays the loop like the original."),
        "LOCK" to ("Scale Lock: новые и перетаскиваемые ноты притягиваются к ближайшей ноте выбранной гаммы (по умолчанию F minor). Выключите для хроматики." to "Scale Lock: new and dragged notes snap to the nearest note of the chosen scale (F minor by default). Turn it off for chromatic work."),
        "FIT" to ("Подогнать все ноты клипа под гамму: нота вне лада сдвигается к ближайшей ноте гаммы." to "Fit all notes of the clip to the scale: an out-of-key note moves to the nearest scale note."),
        "Clear" to ("Очистить список выбранных файлов." to "Clear the list of picked files.")
    )

    fun describe(key: String): String = dict[key]?.let { if (Lang.ru) it.first else it.second } ?: when {
        key.toIntOrNull() != null -> L("Номер дорожки = Track Activator: нажатие включает/выключает (Mute) дорожку.", "Track number = Track Activator: tap to switch the track on/off (Mute).")
        else -> L("Кнопка «$key».", "Button \"$key\".")
    }

    fun show(text: String) { card = text; stamp++ }
}

/** Плашка внизу: подсказка, живое значение ручки или сообщение об ошибке. */
@Composable
fun HelpOverlay(ui: UiState) {
    val ui_msg = ui.message
    LaunchedEffect(Help.version) { if (Help.card != null) { delay(if (Help.on) 7000 else 1500); Help.card = null } }
    LaunchedEffect(ui_msg) { if (ui_msg != null) { delay(4500); if (ui.message == ui_msg) ui.message = null } }
    val text = Help.card ?: ui_msg
    Box(Modifier.fillMaxSize()) {
        if (text != null) Box(Modifier.align(Alignment.BottomCenter).padding(bottom = 28.dp).widthIn(max = 520.dp).background(Pal.panel).border(1.dp, if (Help.card != null) Pal.orange else Pal.red).padding(horizontal = 12.dp, vertical = 8.dp)) {
            Text(text, color = Pal.text, fontSize = 12.sp)
        }
    }
}
