// native-lib.cpp - JNI-мост + полнодуплексный Oboe (вывод + захват), 48 кГц, float, stereo.
#include <jni.h>
#include <unistd.h>
#include <atomic>
#include <memory>
#include <thread>
#include <oboe/Oboe.h>
#include "Engine.h"
#include "treedaw_api.h"

using namespace mdaw;

namespace {
std::unique_ptr<Engine> gEngine;

class AudioIO : public oboe::AudioStreamCallback {
public:
    std::shared_ptr<oboe::AudioStream> out, in;
    std::atomic<bool> running{false};
    std::atomic<bool> wantIn{false};                  // желаемое состояние входа (переживает переоткрытие потоков)
    std::atomic<bool> inputLost{false};               // вход перестал отдавать данные (отключили гарнитуру)
    std::atomic<int> xruns{0};
    std::atomic<oboe::AudioStream*> inRaw{nullptr};   // вход читает только аудиопоток; закрываем с паузой, см. closeInput()
    float inBuf[4096 * 2];
    int cbCount = 0, badReads = 0;
    std::unique_ptr<oboe::LatencyTuner> tuner;        // при xrun увеличивает буфер на burst

    // Вывод: Shared (системный микшер, без эксклюзивного захвата устройства) + буфер 4 burst - чистый звук без щелчков.
    // Вход по умолчанию НЕ открывается: микрофон нужен только для записи (Arm / Monitor In), иначе он даёт шипение и нагрузку.
    bool open() {
        oboe::AudioStreamBuilder b;
        b.setDirection(oboe::Direction::Output)->setPerformanceMode(oboe::PerformanceMode::LowLatency)
            ->setSharingMode(oboe::SharingMode::Shared)->setFormat(oboe::AudioFormat::Float)
            ->setChannelCount(2)->setSampleRate(SR)->setSampleRateConversionQuality(oboe::SampleRateConversionQuality::Medium)
            ->setUsage(oboe::Usage::Media)->setCallback(this);
        if (b.openStream(out) != oboe::Result::OK) { out.reset(); return false; }
        out->setBufferSizeInFrames(out->getFramesPerBurst() * 4);
        tuner = std::make_unique<oboe::LatencyTuner>(*out);
        cbCount = 0; xruns = 0;
        return out->requestStart() == oboe::Result::OK;
    }
    bool openInput() {
        if (in) return true;
        oboe::AudioStreamBuilder ib;
        ib.setDirection(oboe::Direction::Input)->setPerformanceMode(oboe::PerformanceMode::LowLatency)
            ->setSharingMode(oboe::SharingMode::Shared)->setFormat(oboe::AudioFormat::Float)
            ->setChannelCount(1)->setSampleRate(SR)->setInputPreset(oboe::InputPreset::Unprocessed)
            ->setSampleRateConversionQuality(oboe::SampleRateConversionQuality::Medium);
        if (ib.openStream(in) != oboe::Result::OK) { in.reset(); return false; }
        if (in->requestStart() != oboe::Result::OK) { in->close(); in.reset(); return false; }
        badReads = 0; inputLost = false;
        inRaw.store(in.get());
        return true;
    }
    void closeInput() {
        if (!in) return;
        inRaw.store(nullptr);
        usleep(40000);                                // дать аудиопотоку выйти из read()
        in->stop(); in->close(); in.reset();
    }
    bool setInput(bool on) {                          // из UI-потока: Arm / Monitor In / сворачивание приложения
        wantIn = on;
        if (!running) return false;
        if (on) { closeInput(); return openInput(); }   // переоткрываем: после смены устройства выбирается актуальный микрофон
        closeInput(); return true;
    }
    void close() {
        running = false;
        closeInput();
        if (out) out->stop();
        tuner.reset();
        if (out) { out->close(); out.reset(); }
    }
    oboe::DataCallbackResult onAudioReady(oboe::AudioStream*, void* audioData, int32_t numFrames) override {
        float* o = static_cast<float*>(audioData);
        if (numFrames <= 0) return oboe::DataCallbackResult::Continue;
        if (tuner) tuner->tune();
        if (!gEngine) { std::fill(o, o + numFrames * 2, 0.f); return oboe::DataCallbackResult::Continue; }
        if ((++cbCount & 31) == 0 && out) { auto r = out->getXRunCount(); if (r) xruns.store(r.value(), std::memory_order_relaxed); }
        int done = 0;
        while (done < numFrames) {
            int n = std::min(4096, numFrames - done);
            const float* ip = nullptr;
            if (oboe::AudioStream* is = inRaw.load()) {
                auto r = is->read(inBuf, n, 0);
                int got = 0;
                if (r) { got = r.value(); badReads = 0; }
                else if (++badReads > 200) inputLost.store(true, std::memory_order_relaxed);   // ~1 с подряд ошибок чтения
                if (got < 0) got = 0;
                for (int i = got; i < n; i++) inBuf[i] = 0.f;
                ip = inBuf;
            }
            gEngine->process(o + done * 2, n, ip, 1);
            done += n;
        }
        return oboe::DataCallbackResult::Continue;
    }
    // Отключили наушники / Bluetooth / сменили устройство: старый поток закрыт системой. Открываем новый с повторами,
    // потому что сразу после смены маршрута устройство может быть ещё недоступно.
    void onErrorAfterClose(oboe::AudioStream*, oboe::Result) override { if (running) recoverAsync(); }
    void recoverAsync() {
        std::thread([this] {
            inRaw.store(nullptr); usleep(60000);
            if (in) { in->close(); in.reset(); }
            tuner.reset(); out.reset();
            for (int a = 0; a < 12 && running; a++) {
                if (open()) { if (wantIn) openInput(); return; }
                usleep(250000);
            }
            running = false;
        }).detach();
    }
};
AudioIO gIO;

struct FA {   // RAII доступ к float[]
    JNIEnv* e; jfloatArray a; jfloat* p;
    FA(JNIEnv* env, jfloatArray arr) : e(env), a(arr), p(arr ? env->GetFloatArrayElements(arr, nullptr) : nullptr) {}
    ~FA() { if (p) e->ReleaseFloatArrayElements(a, p, 0); }
};
}  // namespace

#define JF(ret, name) extern "C" JNIEXPORT ret JNICALL Java_com_minidaw_app_Native_##name

JF(jboolean, nativeStart)(JNIEnv*, jobject, jboolean input) {
    if (!gEngine) gEngine.reset(new Engine());
    if (gIO.running) return JNI_TRUE;
    (void)input;                       // микрофон открывается лазно: nativeSetInput(true) при Arm/Monitor In
    gIO.running = true;
    if (!gIO.open()) { gIO.recoverAsync(); }       // устройство ещё недоступно (смена маршрута при запуске): пробуем снова в фоне
    return JNI_TRUE;
}
JF(jboolean, paramSet)(JNIEnv*, jobject, jint scope, jint obj, jint idx, jfloat v) { return (gEngine && tdaw_param_set(reinterpret_cast<TdawEngine*>(gEngine.get()), tdaw_param_id(scope, obj, idx), v)) ? JNI_TRUE : JNI_FALSE; }
JF(jstring, paramFormat)(JNIEnv* env, jobject, jint scope, jint idx, jfloat v) {
    char buf[48]; int n = tdaw_param_format(tdaw_param_id(scope, 0, idx), v, buf, sizeof buf);
    return env->NewStringUTF(n >= 0 ? buf : "");
}
JF(jint, nativeXRuns)(JNIEnv*, jobject) { return gIO.xruns.load(); }
JF(jint, nativeScrubs)(JNIEnv*, jobject) { return gEngine ? gEngine->scrubCount.load() : 0; }
JF(void, nativeCheckInput)(JNIEnv*, jobject) { if (gIO.inputLost.exchange(false)) gIO.setInput(true); }   // потерянный вход открываем заново
JF(jboolean, nativeSetInput)(JNIEnv*, jobject, jboolean on) {
    return gIO.setInput(on == JNI_TRUE) ? JNI_TRUE : JNI_FALSE;
}
JF(void, nativeStop)(JNIEnv*, jobject) { gIO.close(); }
JF(void, cmd)(JNIEnv*, jobject, jint op, jint a, jint b, jint c, jfloat f1, jfloat f2) { if (gEngine) gEngine->cmd(op, a, b, c, f1, f2); }
JF(void, snapshot)(JNIEnv* env, jobject, jfloatArray out) {
    if (!gEngine) return;
    FA o(env, out); gEngine->snapshot(o.p);
}
JF(jboolean, setClipAudio)(JNIEnv* env, jobject, jint t, jint s, jfloatArray data, jint frames, jint ch, jint rate, jfloat bars) {
    if (!gEngine) return JNI_FALSE;
    FA d(env, data); return gEngine->setClipAudio(t, s, d.p, frames, ch, rate, bars) ? JNI_TRUE : JNI_FALSE;
}
JF(jboolean, setClipNotes)(JNIEnv* env, jobject, jint t, jint s, jfloatArray data, jint count, jfloat len) {
    if (!gEngine) return JNI_FALSE;
    FA d(env, data); return gEngine->setClipNotes(t, s, d.p, count, len) ? JNI_TRUE : JNI_FALSE;
}
JF(jint, getNotes)(JNIEnv* env, jobject, jint t, jint s, jfloatArray out) {
    if (!gEngine) return 0;
    FA o(env, out); return gEngine->getNotes(t, s, o.p, env->GetArrayLength(out));
}
JF(jboolean, getClipInfo)(JNIEnv* env, jobject, jint t, jint s, jfloatArray out) {
    if (!gEngine) return JNI_FALSE;
    FA o(env, out); return gEngine->getClipInfo(t, s, o.p) ? JNI_TRUE : JNI_FALSE;
}
JF(jboolean, trackCfg)(JNIEnv* env, jobject, jint t, jfloatArray out) {
    if (!gEngine) return JNI_FALSE;
    FA o(env, out); return gEngine->getTrackCfg(t, o.p) ? JNI_TRUE : JNI_FALSE;
}
JF(void, projectCfg)(JNIEnv* env, jobject, jfloatArray out) { if (!gEngine) return; FA o(env, out); gEngine->getProjectCfg(o.p); }
JF(jboolean, duplicateClip)(JNIEnv*, jobject, jint t, jint s, jint t2, jint s2) { return gEngine && gEngine->duplicateClip(t, s, t2, s2) ? JNI_TRUE : JNI_FALSE; }
JF(void, captureScene)(JNIEnv*, jobject, jint dst) { if (gEngine) gEngine->captureScene(dst); }
JF(void, setInstrument)(JNIEnv*, jobject, jint t, jint type) { if (gEngine) gEngine->setInstrument(t, type); }
JF(void, setEffect)(JNIEnv*, jobject, jint t, jint slot, jint type) { if (gEngine) gEngine->setEffect(t, slot, type); }
JF(jboolean, setInstrumentSample)(JNIEnv* env, jobject, jint t, jfloatArray data, jint frames, jint ch, jint rate, jint root) {
    if (!gEngine) return JNI_FALSE;
    FA d(env, data); return gEngine->setInstrumentSample(t, d.p, frames, ch, rate, root) ? JNI_TRUE : JNI_FALSE;
}
JF(void, armBuffer)(JNIEnv*, jobject, jint t) { if (gEngine) gEngine->armBuffer(t); }
JF(void, buildDemo)(JNIEnv*, jobject) { if (gEngine) gEngine->buildDemo(); }
JF(void, cancelRender)(JNIEnv*, jobject) { if (gEngine) gEngine->cancel.store(true); }

static RenderJob makeJob(jint source, jint srcTrack, jint startScene, jdouble beats, jdouble tail, jboolean pre, jboolean ign, jint bits, jboolean dither, jboolean norm) {
    RenderJob j; j.source = source; j.srcTrack = srcTrack; j.startScene = startScene; j.beats = beats; j.tailSec = tail;
    j.preFader = pre; j.ignoreMute = ign; j.bits = bits; j.dither = dither; j.normalize = norm; return j;
}
// fd передаётся во владение нативной стороне (закрывается здесь).
JF(jint, exportToFd)(JNIEnv*, jobject, jint fd, jint source, jint srcTrack, jint startScene, jdouble beats, jdouble tail, jboolean pre, jboolean ign, jint bits, jboolean dither, jboolean norm) {
    if (!gEngine) { ::close(fd); return -1; }
    int r = gEngine->renderToFd(makeJob(source, srcTrack, startScene, beats, tail, pre, ign, bits, dither, norm), fd);
    ::close(fd); return r;
}
JF(jint, bounce)(JNIEnv*, jobject, jint source, jint srcTrack, jint startScene, jdouble beats, jdouble tail, jboolean pre, jint dstTrack, jint dstSlot) {
    if (!gEngine) return -1;
    return gEngine->bounceToClip(makeJob(source, srcTrack, startScene, beats, tail, pre, true, 24, false, false), dstTrack, dstSlot);
}

// ---------------------------------------------------------------- Strudel / Arrangement
#include "Strudel.h"
// out: [0] ok, [1] lenBeats, [2] voice, [3] shape, [4] lpf, [5] hpf, [6] lpfMod, [7] modLo, [8] modHi, [9] modCycles, [10] modShape, [11] noteCount, [12] gain
//      [16 .. 16+4*512)  ноты (start, len, pitch, vel)      [16+2048 .. +2*512)  позиции в тексте (srcStart, srcEnd)
// Возвращает пустую строку при успехе или текст ошибки.
JF(jstring, strudelCompile)(JNIEnv* env, jobject, jstring code, jfloatArray out) {
    const char* cs = env->GetStringUTFChars(code, nullptr); std::string src = cs ? cs : ""; if (cs) env->ReleaseStringUTFChars(code, cs);
    strudel::Result r = strudel::compile(src);
    FA o(env, out); int cap = env->GetArrayLength(out);
    if (cap >= 16 + 2048 + 1024) {
        for (int i = 0; i < 16; i++) o.p[i] = 0.f;
        o.p[0] = r.ok ? 1.f : 0.f; o.p[1] = r.lenBeats; o.p[2] = (float)r.voice; o.p[3] = (float)r.shape; o.p[4] = r.lpf; o.p[5] = r.hpf;
        o.p[6] = r.lpfMod ? 1.f : 0.f; o.p[7] = r.modLo; o.p[8] = r.modHi; o.p[9] = r.modCycles; o.p[10] = (float)r.modShape;
        o.p[11] = (float)r.notes.size(); o.p[12] = r.gain;
        for (size_t i = 0; i < r.notes.size() && i < 512; i++) {
            const auto& n = r.notes[i];
            o.p[16 + i * 4] = n.start; o.p[17 + i * 4] = n.len; o.p[18 + i * 4] = (float)n.pitch; o.p[19 + i * 4] = (float)n.vel;
            o.p[16 + 2048 + i * 2] = (float)n.srcS; o.p[17 + 2048 + i * 2] = (float)n.srcE;
        }
    }
    return env->NewStringUTF(r.ok ? "" : (r.error.empty() ? "error" : r.error.c_str()));
}
JF(jboolean, arrPut)(JNIEnv* env, jobject, jfloatArray places, jint nPlaces, jfloatArray lanes, jint laneFloats) {
    if (!gEngine) return JNI_FALSE;
    FA p(env, places), l(env, lanes); return gEngine->setArrangement(p.p, nPlaces, l.p, laneFloats) ? JNI_TRUE : JNI_FALSE;
}
JF(jint, arrPoll)(JNIEnv* env, jobject, jfloatArray out) {
    if (!gEngine) return 0;
    FA o(env, out); return gEngine->pollArrEvents(o.p, env->GetArrayLength(out) / 3);
}
JF(void, analyzerStats)(JNIEnv* env, jobject, jfloatArray out) { if (!gEngine) return; FA o(env, out); gEngine->analyzerStats(o.p); }
JF(void, analyzerScope)(JNIEnv* env, jobject, jfloatArray l, jfloatArray r, jint n) {
    if (!gEngine) return; FA a(env, l), b(env, r); gEngine->analyzerScope(a.p, b.p, n);
}
JF(void, analyzerEnable)(JNIEnv*, jobject, jboolean on) { if (gEngine) gEngine->analyzerOn.store(on == JNI_TRUE); }
JF(void, analyzerReset)(JNIEnv*, jobject) { if (gEngine) gEngine->analyzerReset(); }
JF(jint, sliceClip)(JNIEnv* env, jobject, jint t, jint s, jint mode, jint param, jfloat sens, jintArray out) {
    if (!gEngine || env->GetArrayLength(out) < 64) return 0;
    int tmp[64]; int n = gEngine->sliceClip(t, s, mode, param, sens, tmp); env->SetIntArrayRegion(out, 0, n, tmp); return n;
}
JF(jboolean, clipToSampler)(JNIEnv*, jobject, jint t, jint s, jint dt, jint root, jint playMode, jint sliceMode, jint param, jfloat sens) {
    if (!gEngine) return JNI_FALSE; return gEngine->clipToSampler(t, s, dt, root, playMode, sliceMode, param, sens) ? JNI_TRUE : JNI_FALSE;
}
JF(jboolean, splitStems)(JNIEnv* env, jobject, jint t, jint s, jintArray dst) {
    if (!gEngine) return JNI_FALSE;
    jint d[4]; env->GetIntArrayRegion(dst, 0, 4, d); return gEngine->splitStems(t, s, d) ? JNI_TRUE : JNI_FALSE;
}
JF(jint, waveform)(JNIEnv* env, jobject, jint t, jint s, jint bins, jfloatArray out) {
    if (!gEngine) return 0; FA o(env, out); if (env->GetArrayLength(out) < bins * 2) return 0; return gEngine->waveform(t, s, bins, o.p);
}
JF(void, setArrExportStart)(JNIEnv*, jobject, jdouble b) { if (gEngine) gEngine->arrExportStart.store(b); }

// ------------------------------------------------------------------ музыкальная теория (UI-поток, см. Theory.h)
#include "Theory.h"
namespace {
std::string jstr(JNIEnv* env, jstring s) { if (!s) return ""; const char* c = env->GetStringUTFChars(s, nullptr); std::string r = c ? c : ""; if (c) env->ReleaseStringUTFChars(s, c); return r; }
}
JF(jstring, theoryScales)(JNIEnv* env, jobject) {
    std::string s; for (int i = 0; i < mdaw::theory::N_SCALES; i++) { if (i) s += "\n"; s += mdaw::theory::SCALES[i].name; }
    return env->NewStringUTF(s.c_str());
}
JF(jint, theoryScaleMask)(JNIEnv*, jobject, jint scale, jint root) { return mdaw::theory::scaleMask(scale, root); }
/** Диатонические аккорды тональности: строки "символ|римская цифра|функция|ноты через запятую". */
JF(jstring, theoryDiatonic)(JNIEnv* env, jobject, jint root, jint scale, jint ext) {
    using namespace mdaw::theory; std::string out;
    for (int d = 0; d < 7; d++) {
        Chord c; if (!diatonicChord(root, scale, d, ext, c)) continue;
        std::vector<int> p = chordPitches(c, 48 + c.root); if (!out.empty()) out += "\n";
        out += c.symbol + "|" + c.roman + "|" + c.func + "|";
        for (size_t i = 0; i < p.size(); i++) { if (i) out += ","; out += std::to_string(p[i]); }
    }
    return env->NewStringUTF(out.c_str());
}
/** spec: строки "ключ=значение" через \n: root, scale, prog, beats, voicing, octave, bass, arp, step, rhythm, vel, seed. out[0]=count, out[1]=lenBeats, далее (start,len,pitch,vel). */
JF(jstring, theoryBuild)(JNIEnv* env, jobject, jstring spec, jfloatArray out) {
    using namespace mdaw::theory; BuildSpec sp; std::string text = jstr(env, spec); size_t pos = 0;
    while (pos < text.size()) {
        size_t nl = text.find('\n', pos); if (nl == std::string::npos) nl = text.size();
        std::string line = text.substr(pos, nl - pos); pos = nl + 1; size_t eq = line.find('='); if (eq == std::string::npos) continue;
        std::string k = line.substr(0, eq), v = line.substr(eq + 1);
        if (k == "root") sp.root = std::atoi(v.c_str()); else if (k == "scale") sp.scale = std::atoi(v.c_str()); else if (k == "prog") sp.prog = v;
        else if (k == "beats") sp.beatsPer = (float)std::atof(v.c_str()); else if (k == "voicing") sp.voicing = std::atoi(v.c_str()); else if (k == "octave") sp.octave = std::atoi(v.c_str());
        else if (k == "bass") sp.bass = std::atoi(v.c_str()); else if (k == "arp") sp.arp = std::atoi(v.c_str()); else if (k == "step") sp.arpStep = (float)std::atof(v.c_str());
        else if (k == "rhythm") sp.rhythm = std::atoi(v.c_str()); else if (k == "vel") sp.vel = std::atoi(v.c_str()); else if (k == "seed") sp.seed = (unsigned)std::atoi(v.c_str());
    }
    sp.root = mod12(sp.root); if (sp.scale < 0 || sp.scale >= N_SCALES) sp.scale = 0; sp.beatsPer = std::max(0.5f, std::min(32.f, sp.beatsPer)); sp.arpStep = std::max(0.125f, std::min(2.f, sp.arpStep));
    std::vector<NoteOut> notes; float len = 4.f; std::string summary, err;
    if (!buildProgression(sp, notes, len, summary, err)) return env->NewStringUTF(("ERR " + err).c_str());
    FA o(env, out); int cap = (env->GetArrayLength(out) - 2) / 4; int n = std::min((int)notes.size(), cap);
    o.p[0] = (float)n; o.p[1] = len;
    for (int i = 0; i < n; i++) { o.p[2 + i * 4] = notes[i].start; o.p[3 + i * 4] = notes[i].len; o.p[4 + i * 4] = (float)notes[i].pitch; o.p[5 + i * 4] = (float)notes[i].vel; }
    return env->NewStringUTF(summary.c_str());
}
/** Анализ MIDI-клипа: data = (start,len,pitch,vel)*count. */
JF(jstring, theoryAnalyze)(JNIEnv* env, jobject, jfloatArray data, jint count, jfloat lenBeats, jfloat step) {
    using namespace mdaw::theory; FA d(env, data); std::vector<InNote> n;
    int cap = env->GetArrayLength(data) / 4; for (int i = 0; i < count && i < cap; i++) n.push_back({d.p[i * 4], d.p[i * 4 + 1], (int)d.p[i * 4 + 2]});
    return env->NewStringUTF(analyze(n, lenBeats, step).c_str());
}
JF(jstring, theoryDetect)(JNIEnv* env, jobject, jintArray pitches, jboolean flats) {
    using namespace mdaw::theory; int n = env->GetArrayLength(pitches); std::vector<jint> p(n > 0 ? n : 1); if (n > 0) env->GetIntArrayRegion(pitches, 0, n, p.data());
    std::vector<int> v(p.begin(), p.begin() + n); Detected d = detectChord(v, flats == JNI_TRUE);
    return env->NewStringUTF(d.ok ? d.name.c_str() : "?");
}

// ================= Анализаторы (Meters.h) =================
#include "Meters.h"
namespace {
mdaw::meters::Spectrum gSpec; std::vector<float> gTarget; bool gTargetOn = false; int gCapSr = 48000;
}
JF(void, metersCfg)(JNIEnv*, jobject, jint channel, jfloat slope, jfloat attack, jfloat release, jfloat holdFall) {
    gSpec.channel = channel; gSpec.slopeDb = slope; gSpec.attack = attack; gSpec.release = release; gSpec.holdFall = holdFall;
}
// out: [0..255] текущий спектр дБ, [256..511] пик-холд, [512..767] целевая кривая (0 если нет), [768] самая громкая частота Гц, [769] её уровень, [770] нота 0..11 (-1 нет), [771] центы, [772] есть цель
JF(void, metersSpectrum)(JNIEnv* env, jobject, jfloatArray out, jboolean clearPeaks) {
    using namespace mdaw::meters; if (!gEngine || env->GetArrayLength(out) < 3 * NB + 5) return;
    static float l[FFT_N], r[FFT_N]; gEngine->analyzerScope(l, r, FFT_N);
    if (clearPeaks == JNI_TRUE) gSpec.clearPeaks();
    gSpec.process(l, r); FA o(env, out);
    for (int i = 0; i < NB; i++) { o.p[i] = gSpec.cur[i]; o.p[NB + i] = gSpec.peak[i]; o.p[2 * NB + i] = gTargetOn ? gTarget[i] : 0.f; }
    int cents = 0; const char* nm = noteName(gSpec.loudHz, &cents); int idx = -1;
    static const char* N[12] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
    for (int i = 0; i < 12; i++) if (std::strcmp(nm, N[i]) == 0) idx = i;
    o.p[3 * NB] = gSpec.loudHz; o.p[3 * NB + 1] = gSpec.loudDb; o.p[3 * NB + 2] = gSpec.loudHz > 0 ? (float)idx : -1.f; o.p[3 * NB + 3] = (float)cents; o.p[3 * NB + 4] = gTargetOn ? 1.f : 0.f;
}
JF(jboolean, metersTargetPcm)(JNIEnv* env, jobject, jfloatArray pcm, jint n, jfloat sr) {
    using namespace mdaw::meters; if (!pcm || n < FFT_N) return JNI_FALSE;
    FA a(env, pcm); gTarget.assign(NB, 0.f); targetFromPcm(a.p, n, sr, gSpec.slopeDb, gTarget.data()); gTargetOn = true; return JNI_TRUE;
}
// Целевая кривая из накопленного среднего спектра мастера («снимок референса»)
JF(jboolean, metersTargetFromAverage)(JNIEnv*, jobject) {
    using namespace mdaw::meters; if (gSpec.avgN < 5) return JNI_FALSE;
    gTarget.assign(NB, 0.f); double m = 0; for (int i = 0; i < NB; i++) m += gSpec.avg[i]; m /= NB; for (int i = 0; i < NB; i++) gTarget[i] = (float)(gSpec.avg[i] - m); gTargetOn = true; return JNI_TRUE;
}
JF(void, metersTargetClear)(JNIEnv*, jobject) { gTargetOn = false; }
JF(void, metersResetAverage)(JNIEnv*, jobject) { gSpec.resetAvg(); }
// out: points значений L, затем points значений R; hz[0] = найденная частота, hz[1] = длительность окна, секунды
JF(void, metersScope)(JNIEnv* env, jobject, jfloatArray out, jint points, jint winLen, jfloat periods, jboolean track, jfloatArray info) {
    using namespace mdaw::meters; if (!gEngine || points < 8 || env->GetArrayLength(out) < 2 * points) return;
    static float l[8192], r[8192]; gEngine->analyzerScope(l, r, 8192);
    std::vector<float> a(points), b(points); float hz = 0; float dur = scopeWindow(l, r, 8192, 48000.f, points, winLen, periods, track == JNI_TRUE, a.data(), b.data(), &hz);
    FA o(env, out); for (int i = 0; i < points; i++) { o.p[i] = a[i]; o.p[points + i] = b[i]; }
    if (info && env->GetArrayLength(info) >= 2) { FA f(env, info); f.p[0] = hz; f.p[1] = dur; }
}
// xs, ys, band — по n значений; mode 0 Scaled, 1 Linear, 2 Lissajous
JF(void, metersVector)(JNIEnv* env, jobject, jfloatArray xs, jfloatArray ys, jfloatArray band, jint n, jint mode) {
    using namespace mdaw::meters; if (!gEngine || n < 1 || n > 8192) return;
    static float l[8192], r[8192]; static uint8_t bd[8192]; static float x[8192], y[8192]; gEngine->analyzerScope(l, r, n);
    vectorPoints(l, r, n, mode, x, y, bd); FA a(env, xs), b(env, ys), c(env, band);
    for (int i = 0; i < n; i++) { a.p[i] = x[i]; b.p[i] = y[i]; c.p[i] = (float)bd[i]; }
}
// 0 mom, 1 short, 2 integrated, 3 true peak, 4 peakL, 5 peakR, 6 rmsL, 7 rmsR, 8 corr, 9 balance, 10 width, 11 LRA, 12 PLR, 13 crest, 14 maxPeakL, 15 maxPeakR
JF(void, metersStats)(JNIEnv* env, jobject, jfloatArray out) {
    using namespace mdaw::meters; if (!gEngine || env->GetArrayLength(out) < 16) return;
    mdaw::Analyzer& an = gEngine->analyzer(); FA o(env, out);
    static float l[4096], r[4096]; gEngine->analyzerScope(l, r, 4096); float bal, wid; balanceWidth(l, r, 4096, &bal, &wid);
    float integ = an.integrated(), tp = an.truePeakDb.load();
    o.p[0] = an.momentary.load(); o.p[1] = an.shortTerm.load(); o.p[2] = integ; o.p[3] = tp;
    o.p[4] = an.peakL.load(); o.p[5] = an.peakR.load(); o.p[6] = an.rmsL.load(); o.p[7] = an.rmsR.load();
    o.p[8] = an.corr.load(); o.p[9] = bal; o.p[10] = wid; o.p[11] = loudnessRange(an);
    o.p[12] = (integ > -100.f && tp > -100.f) ? tp - integ : 0.f;
    float mp = std::max(an.maxPeakL.load(), an.maxPeakR.load()), rm = 0.5f * (an.rmsL.load() + an.rmsR.load()); o.p[13] = (rm > -100.f && mp > -100.f) ? mp - rm : 0.f;
    o.p[14] = an.maxPeakL.load(); o.p[15] = an.maxPeakR.load();
}
// Последние cols колонок waveform (старые -> новые), по 5 значений: min, max, rms низ, rms середина, rms верх. Возвращает число колонок.
JF(jint, metersWave)(JNIEnv* env, jobject, jfloatArray out, jint cols) {
    if (!gEngine || cols < 1 || cols > mdaw::Analyzer::WCOLS || env->GetArrayLength(out) < cols * 5) return 0;
    mdaw::Analyzer& an = gEngine->analyzer(); int wc = an.wcol.load(std::memory_order_acquire); FA o(env, out);
    for (int i = 0; i < cols; i++) { int c = wc - cols + i; mdaw::Analyzer::Col k = c >= 0 ? an.cols[c & (mdaw::Analyzer::WCOLS - 1)] : mdaw::Analyzer::Col{0, 0, 0, 0, 0};
        o.p[5 * i] = k.mn > 1e8f ? 0.f : k.mn; o.p[5 * i + 1] = k.mx < -1e8f ? 0.f : k.mx; o.p[5 * i + 2] = k.lo; o.p[5 * i + 3] = k.mid; o.p[5 * i + 4] = k.hi; }
    return std::min(cols, wc);
}
// Включает захват последних seconds секунд (выделение один раз, на UI-потоке). seconds = 0 выключает запись.
JF(jboolean, metersCapture)(JNIEnv*, jobject, jint seconds, jint sr) {
    if (!gEngine) return JNI_FALSE; mdaw::Analyzer& an = gEngine->analyzer();
    if (seconds <= 0) { an.cap.store(nullptr); return JNI_TRUE; }
    static float* buf = nullptr; static int lenAlloc = 0; gCapSr = sr > 0 ? sr : 48000; int need = seconds * gCapSr;
    if (buf == nullptr || need > lenAlloc) { an.cap.store(nullptr); buf = new (std::nothrow) float[(size_t)need * 2]; if (!buf) return JNI_FALSE; lenAlloc = need; std::memset(buf, 0, sizeof(float) * (size_t)need * 2); }
    an.capPos.store(0); an.capLen.store(need); an.cap.store(buf); return JNI_TRUE;
}
JF(jint, metersSave)(JNIEnv* env, jobject, jstring path, jfloat seconds) {
    if (!gEngine) return -1; const char* p = env->GetStringUTFChars(path, nullptr); int n = mdaw::meters::saveCapture(gEngine->analyzer(), p, seconds, gCapSr); env->ReleaseStringUTFChars(path, p); return n;
}

#include "Params.h"
// ================= Tree Arrangement =================
JF(jboolean, setSections)(JNIEnv* env, jobject, jfloatArray data, jint count) {
    if (!gEngine) return JNI_FALSE; FA a(env, data); return gEngine->setSections(a.p, count) ? JNI_TRUE : JNI_FALSE;
}
// action: 0 on/off (a = 0/1), 1 launch, 2 queue, 3 branch, 4 fill (a = node, b = held), 5 stop
JF(void, sectionCmd)(JNIEnv*, jobject, jint action, jint a, jint b) {
    if (!gEngine) return;
    switch (action) {
        case 0: gEngine->cmd(mdaw::OP_SEC_ON, a, b, 0, 0, 0); break;
        case 1: gEngine->cmd(mdaw::OP_SEC_LAUNCH, a, 0, 0, 0, 0); break;
        case 2: gEngine->cmd(mdaw::OP_SEC_QUEUE, a, 0, 0, 0, 0); break;
        case 3: gEngine->cmd(mdaw::OP_SEC_BRANCH, a, 0, 0, 0, 0); break;
        case 4: gEngine->cmd(mdaw::OP_SEC_FILL, a, b, 0, 0, 0); break;
        case 5: gEngine->cmd(mdaw::OP_SEC_STOP, 0, 0, 0, 0, 0); break;
    }
}
JF(void, sectionState)(JNIEnv* env, jobject, jfloatArray out) { if (!gEngine || env->GetArrayLength(out) < 4) return; FA o(env, out); gEngine->getSectionState(o.p); }

// Аудио клипа (interleaved стерео, 48 кГц) для сохранения в WAV проекта; null, если клип не аудио
JF(jfloatArray, clipAudio)(JNIEnv* env, jobject, jint t, jint s, jint frames) {
    if (!gEngine || frames <= 0) return nullptr;
    std::vector<float> tmp((size_t)frames * 2); int n = gEngine->copyClipAudio(t, s, tmp.data(), frames); if (n <= 0) return nullptr;
    jfloatArray r = env->NewFloatArray(n * 2); env->SetFloatArrayRegion(r, 0, n * 2, tmp.data()); return r;
}

JF(jstring, paramHint)(JNIEnv* env, jobject, jint scope, jint idx, jboolean ru) {
    const mdaw::params::Desc* d = mdaw::params::find(scope, idx); return env->NewStringUTF(d ? mdaw::params::hintText(*d, ru == JNI_TRUE) : "");
}

// ================= Audio -> MIDI =================
#include "AudioToMidi.h"
// mode: 0 мелодия, 1 ударные. Возвращает число нот; out: (start, len, pitch, vel) на ноту, старт/длина в долях клипа.
JF(jint, audioToMidi)(JNIEnv* env, jobject, jint t, jint s, jint frames, jfloat lenBeats, jint mode, jfloat sens, jfloat grid, jint mask, jfloatArray out) {
    if (!gEngine || frames < 2048 || lenBeats <= 0.f) return 0;
    std::vector<float> st((size_t)frames * 2); int n = gEngine->copyClipAudio(t, s, st.data(), frames); if (n < 2048) return 0;
    std::vector<float> l(n), r(n); for (int i = 0; i < n; i++) { l[i] = st[2 * i]; r[i] = st[2 * i + 1]; }
    mdaw::a2m::Opts o; o.lenBeats = lenBeats; o.sens = sens; o.grid = grid; o.scaleMask = mask;
    std::vector<mdaw::a2m::Note> v = mode == 1 ? mdaw::a2m::drums(l.data(), r.data(), n, 48000, o) : mdaw::a2m::melody(l.data(), r.data(), n, 48000, o);
    int cap = env->GetArrayLength(out) / 4; int cnt = std::min((int)v.size(), cap); FA f(env, out);
    for (int i = 0; i < cnt; i++) { f.p[4 * i] = v[i].start; f.p[4 * i + 1] = v[i].len; f.p[4 * i + 2] = (float)v[i].pitch; f.p[4 * i + 3] = (float)v[i].vel; }
    return cnt;
}

#include "MidiFile.h"
// Собирает Standard MIDI File (Type 1). notes: (track, start, len, pitch, vel) на ноту, старт/длина в долях; names/channels - по дорожкам.
JF(jbyteArray, midiBuild)(JNIEnv* env, jobject, jdouble bpm, jint tsNum, jint tsDen, jstring title, jobjectArray names, jintArray channels, jfloatArray notes, jint count) {
    smf::Song s; s.bpm = bpm; s.tsNum = tsNum; s.tsDen = tsDen;
    const char* tt = env->GetStringUTFChars(title, nullptr); s.title = tt; env->ReleaseStringUTFChars(title, tt);
    int nt = env->GetArrayLength(names); jint* ch = env->GetIntArrayElements(channels, nullptr);
    for (int i = 0; i < nt; i++) { jstring js = (jstring)env->GetObjectArrayElement(names, i); const char* c = env->GetStringUTFChars(js, nullptr);
        smf::Track tr; tr.name = c; tr.channel = ch[i]; s.tracks.push_back(tr); env->ReleaseStringUTFChars(js, c); env->DeleteLocalRef(js); }
    env->ReleaseIntArrayElements(channels, ch, JNI_ABORT);
    { FA f(env, notes); int n = std::min((int)count, env->GetArrayLength(notes) / 5);
      for (int i = 0; i < n; i++) { const float* q = f.p + 5 * i; s.notes.push_back({(int)q[0], q[1], q[2], (int)q[3], (int)q[4]}); } }
    std::vector<uint8_t> b = smf::build(s); jbyteArray o = env->NewByteArray((jsize)b.size()); env->SetByteArrayRegion(o, 0, (jsize)b.size(), (const jbyte*)b.data()); return o;
}

#include "MidiMap.h"
static mmap::Mapper gMidiMap;
static std::atomic<int> gMidiTrack{-1};
static std::atomic<int> gMidiLastCc{-1};
JF(void, midiSetTrack)(JNIEnv*, jobject, jint t) { gMidiTrack.store(t); }
// Вызывается из потока MidiReceiver. Возвращает mmap::Kind (3 = Param, 4 = Learned: привязка создана).
JF(jint, midiIn)(JNIEnv*, jobject, jint status, jint d1, jint d2) {
    if (!gEngine) return 0;
    mmap::Out o = gMidiMap.handle((uint8_t)status, (uint8_t)d1, (uint8_t)d2); int t = gMidiTrack.load();
    switch (o.kind) {
        case mmap::NoteOn: if (t >= 0) gEngine->cmd(mdaw::OP_NOTE_ON, t, o.a, o.b, 0, 0); break;
        case mmap::NoteOff: if (t >= 0) gEngine->cmd(mdaw::OP_NOTE_OFF, t, o.a, 0, 0, 0); break;
        case mmap::AllOff: gEngine->cmd(mdaw::OP_ALL_OFF, 0, 0, 0, 0, 0); break;
        case mmap::Param: tdaw_param_set_norm(reinterpret_cast<TdawEngine*>(gEngine.get()), o.id, o.norm); gMidiLastCc.store(o.a); break;
        case mmap::Learned: tdaw_param_set_norm(reinterpret_cast<TdawEngine*>(gEngine.get()), o.id, o.norm); gMidiLastCc.store(o.a); break;
        default: break;
    }
    return (jint)o.kind;
}
JF(jint, midiLastCc)(JNIEnv*, jobject) { return gMidiLastCc.exchange(-1); }
JF(void, midiLearn)(JNIEnv*, jobject, jint id) { if (id == 0) gMidiMap.cancelLearn(); else gMidiMap.learn((uint32_t)id); }
JF(jint, midiLearning)(JNIEnv*, jobject) { return (jint)gMidiMap.learning(); }
JF(void, midiBind)(JNIEnv*, jobject, jint ch, jint cc, jint id) { gMidiMap.bind(ch, cc, (uint32_t)id); }
JF(void, midiUnbindId)(JNIEnv*, jobject, jint id) { gMidiMap.unbindId((uint32_t)id); }
JF(void, midiMapClear)(JNIEnv*, jobject) { gMidiMap.clear(); }
JF(jint, midiMapList)(JNIEnv* env, jobject, jintArray out) {
    jint* p = env->GetIntArrayElements(out, nullptr); int n = gMidiMap.list(p, env->GetArrayLength(out)); env->ReleaseIntArrayElements(out, p, 0); return n;
}
JF(jint, paramId)(JNIEnv*, jobject, jint scope, jint obj, jint idx) { return (jint)tdaw_param_id(scope, obj, idx); }
JF(jint, paramCount)(JNIEnv*, jobject, jint scope) { return tdaw_param_count(scope); }
JF(jstring, paramName)(JNIEnv* env, jobject, jint scope, jint index) { TdawParamInfo i; return env->NewStringUTF(tdaw_param_info(scope, index, &i) ? i.name : ""); }
JF(jint, paramIdx)(JNIEnv*, jobject, jint scope, jint index) { TdawParamInfo i; return tdaw_param_info(scope, index, &i) ? i.idx : -1; }
