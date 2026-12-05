#include "Engine.h"
#include "Slicer.h"
#include <cstdio>
#include <cmath>
#include <memory>
#include <vector>
using namespace mdaw;
int fails = 0;
#define CHECK(c) do { if (!(c)) { printf("FAIL %s line %d\n", #c, __LINE__); fails++; } } while (0)
// петля 4 доли при 120 BPM (2 c): удары-клики на долях 0,1,2,3 разной высоты
static std::vector<float> loop(int& frames) {
    frames = 96000; std::vector<float> o((size_t)frames * 2, 0.f); unsigned r = 7;
    for (int b = 0; b < 4; b++) { int st = b * 24000; float f = 80.f + 40.f * b;
        for (int i = 0; i < 9000; i++) { float env = std::exp(-i / 2200.f); r = r * 1664525u + 1013904223u; float nz = ((int)(r >> 9) / 4194304.f - 1.f) * 0.15f;
            float v = (std::sin(2.f * 3.14159265f * f * i / 48000.f) * 0.8f + nz) * env; o[(size_t)(st + i) * 2] = v; o[(size_t)(st + i) * 2 + 1] = v; } }
    return o;
}
static double rms(const std::vector<float>& v, size_t a, size_t b) { double s = 0; for (size_t i = a; i < b && i < v.size(); i++) s += v[i] * v[i]; return std::sqrt(s / std::max<size_t>(1, b - a)); }
// играть note на дорожке 1 в течение ms, потом note off, ещё tail мс; возвращает левый канал
static std::vector<float> play(Engine& e, int tr, int note, int onMs, int totalMs) {
    std::vector<float> out; std::vector<float> o(512 * 2); int blocks = totalMs * 48 / 512; int offAt = onMs * 48 / 512;
    e.cmd(OP_NOTE_ON, tr, note, 110, 0, 0);
    for (int b = 0; b < blocks; b++) { if (b == offAt) e.cmd(OP_NOTE_OFF, tr, note, 0, 0, 0); e.process(o.data(), 512, nullptr, 0); for (int i = 0; i < 512; i++) { if (!std::isfinite(o[i * 2])) { printf("NaN!\n"); fails++; } out.push_back(o[i * 2]); } }
    return out;
}
int main() {
    int frames; auto lp = loop(frames);
    auto e = std::make_unique<Engine>(); std::vector<float> o(1024);
    e->cmd(OP_TRK_CREATE, 0, TT_AUDIO, -1, 0, 0); e->cmd(OP_TRK_CREATE, 1, TT_INST, -1, 0, 0); e->process(o.data(), 512, nullptr, 0);
    CHECK(e->setClipAudio(0, 0, lp.data(), frames, 2, 48000, 1.f)); e->process(o.data(), 512, nullptr, 0);
    float c[32]; CHECK(e->getClipInfo(0, 0, c)); printf("lenBeats=%.2f\n", c[1]);
    int pos[64];
    // ---- нарезка
    int n = e->sliceClip(0, 0, slicer::BEAT_1_4, 0, 0.5f, pos); printf("grid 1/4: n=%d\n", n); CHECK(n == 4); for (int i = 0; i < n; i++) CHECK(std::abs(pos[i] - i * 24000) <= 2);
    n = e->sliceClip(0, 0, slicer::REGIONS, 8, 0.5f, pos); CHECK(n == 8); CHECK(pos[0] == 0 && pos[1] == 12000);
    n = e->sliceClip(0, 0, slicer::BEAT_1_16, 0, 0.5f, pos); CHECK(n == 16);
    n = e->sliceClip(0, 0, slicer::TRANSIENT, 0, 0.5f, pos); printf("transients: n=%d:", n); for (int i = 0; i < n; i++) printf(" %d", pos[i]); printf("\n");
    CHECK(n >= 4 && n <= 6);
    for (int b = 0; b < 4; b++) { bool found = false; for (int i = 0; i < n; i++) if (std::abs(pos[i] - b * 24000) < 1500) found = true; CHECK(found); }
    // ---- сэмплер: Slice
    e->setInstrument(1, 5); e->process(o.data(), 512, nullptr, 0);
    CHECK(e->clipToSampler(0, 0, 1, 36, 2, slicer::BEAT_1_4, 0, 0.5f)); e->process(o.data(), 512, nullptr, 0);
    auto s1 = play(*e, 1, 37, 20, 1200);   // слайс 1 (доля 1) 500 мс
    double inSlice = rms(s1, 2000, 20000), afterSlice = rms(s1, 26000, 57000);
    printf("slice1 rms in=%.4f after=%.6f\n", inSlice, afterSlice); CHECK(inSlice > 0.005); CHECK(afterSlice < inSlice * 0.02);
    auto s2 = play(*e, 1, 36 + 9, 20, 300); double none = rms(s2, 0, s2.size()); CHECK(none < 1e-6);   // вне диапазона слайсов - тишина
    // Trigger: note off сразу, слайс всё равно звучит
    auto s3 = play(*e, 1, 38, 5, 800); CHECK(rms(s3, 2000, 15000) > 0.005);
    // Gate: note off обрывает
    e->cmd(OP_INST_SET, 1, 13, 0, 1.f, 0); e->process(o.data(), 512, nullptr, 0);
    auto s4 = play(*e, 1, 38, 20, 800); double gateTail = rms(s4, 20000, 38000); printf("gate tail=%.6f\n", gateTail); CHECK(gateTail < 0.003);
    // ---- One-Shot: игнорирует note off в режиме Trigger и играет сэмпл (с транспонированием)
    e->cmd(OP_INST_SET, 1, 13, 0, 0.f, 0); e->cmd(OP_INST_SET, 1, 11, 0, 0.5f, 0); e->process(o.data(), 512, nullptr, 0);
    auto s5 = play(*e, 1, 36, 10, 2300); CHECK(rms(s5, 1000, 10000) > 0.005); CHECK(rms(s5, 72000, 80000) > 0.003);   // 4-я доля звучит, хотя note off был сразу
    // ---- Classic: корень 36 - играет оригинал; октавой выше вдвое быстрее (конец раньше)
    e->cmd(OP_INST_SET, 1, 11, 0, 0.f, 0); e->process(o.data(), 512, nullptr, 0);
    auto s6 = play(*e, 1, 36, 2300, 2400); CHECK(rms(s6, 1000, 10000) > 0.005);
    auto s7 = play(*e, 1, 48, 2300, 2400); double late7 = rms(s7, 60000, 100000); printf("classic +12 late=%.6f\n", late7); CHECK(late7 < 0.001);
    printf(fails ? "FAILED %d\n" : "ALL OK\n", fails); return fails != 0;
}
