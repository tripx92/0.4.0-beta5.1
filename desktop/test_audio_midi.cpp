#include "AudioToMidi.h"
#include <cstdio>
#include <random>
using namespace mdaw; using namespace mdaw::a2m;
static int fails = 0;
#define CK(c, m) do { if (!(c)) { printf("FAIL %s\n", m); fails++; } } while (0)
static float hzOf(int midi) { return 440.f * std::pow(2.f, (midi - 69) / 12.f); }
int main() {
    const int sr = 48000; const float bpm = 120.f; const float spb = 60.f / bpm * sr;     // кадров на долю
    // --- мелодия: C4 E4 G4 C5 по полдоли с паузами, 4 доли = 2 с
    { int N = (int)(4 * spb); std::vector<float> x(N, 0.f); int notes[4] = {60, 64, 67, 72};
      for (int k = 0; k < 4; k++) { int a = (int)(k * spb), b = (int)((k + 0.85f) * spb); double ph = 0; for (int i = a; i < b; i++) { float env = std::min(1.f, (i - a) / 400.f) * std::min(1.f, (b - i) / 800.f); ph += 2 * M_PI * hzOf(notes[k]) / sr; x[i] = 0.4f * env * (std::sin(ph) + 0.4f * std::sin(2 * ph)); } }
      Opts o; o.lenBeats = 4.f; o.grid = 0.25f; auto v = melody(x.data(), nullptr, N, sr, o);
      for (auto& n : v) printf("  note %d @%.2f len %.2f vel %d\n", n.pitch, n.start, n.len, n.vel);
      CK(v.size() == 4, "4 notes found"); if (v.size() == 4) for (int k = 0; k < 4; k++) { CK(v[k].pitch == notes[k], "pitch"); CK(std::fabs(v[k].start - k) < 0.3f, "start"); CK(v[k].len > 0.5f && v[k].len <= 1.f, "len"); } }
    // --- слегка расстроенная мелодия + привязка к F minor (маска F G Ab Bb C Db Eb)
    { int N = (int)(4 * spb); std::vector<float> x(N, 0.f); float cents[4] = {+30, -25, +20, -30}; int notes[4] = {65, 68, 70, 72};   // F4 Ab4 Bb4 C5
      for (int k = 0; k < 4; k++) { int a = (int)(k * spb), b = (int)((k + 0.9f) * spb); double ph = 0; for (int i = a; i < b; i++) { ph += 2 * M_PI * hzOf(notes[k]) * std::pow(2.f, cents[k] / 1200.f) / sr; x[i] = 0.4f * std::sin(ph) * std::min(1.f, (i - a) / 300.f); } }
      int mask = 0; for (int pc : {5, 7, 8, 10, 0, 1, 3}) mask |= 1 << pc; Opts o; o.scaleMask = mask; auto v = melody(x.data(), nullptr, N, sr, o);
      CK(v.size() == 4, "detuned: 4 notes"); if (v.size() == 4) for (int k = 0; k < 4; k++) CK(v[k].pitch == notes[k], "detuned snapped to scale"); }
    // --- повтор одной ноты (две атаки подряд) и тишина между
    { int N = (int)(4 * spb); std::vector<float> x(N, 0.f); double ph = 0; for (int rep = 0; rep < 2; rep++) { int a = (int)(rep * spb), b = (int)((rep + 0.9f) * spb); for (int i = a; i < b; i++) { ph += 2 * M_PI * hzOf(57) / sr; x[i] = 0.5f * std::sin(ph) * std::min(1.f, (i - a) / 200.f) * std::exp(-(i - a) / (0.6f * spb)); } }
      Opts o; auto v = melody(x.data(), nullptr, N, sr, o); CK(v.size() == 2 && v[0].pitch == 57 && v[1].pitch == 57, "repeated A3 twice"); }
    // --- тишина и шум: нот нет
    { int N = 96000; std::vector<float> x(N, 0.f); Opts o; CK(melody(x.data(), nullptr, N, sr, o).empty(), "silence -> no notes"); }
    // --- ударные: kick 36 на 0 и 2, snare 38 на 1 и 3, hat 42 на 0.5, 1.5, 2.5, 3.5
    { int N = (int)(4 * spb); std::vector<float> x(N, 0.f); std::mt19937 rng(7); std::uniform_real_distribution<float> U(-1.f, 1.f);
      auto kick = [&](int a) { double ph = 0; for (int i = 0; i < 9000 && a + i < N; i++) { float f = 45.f + 110.f * std::exp(-i / 700.f); ph += 2 * M_PI * f / sr; x[a + i] += 0.9f * std::sin(ph) * std::exp(-i / 3500.f); } };
      auto snare = [&](int a) { float lp1 = 0, lp2 = 0; for (int i = 0; i < 9000 && a + i < N; i++) { float n = U(rng); lp1 += 0.25f * (n - lp1); lp2 += 0.04f * (lp1 - lp2); x[a + i] += 0.5f * (2.2f * (lp1 - lp2) + 0.3f * std::sin(2 * M_PI * 190 * i / sr)) * std::exp(-i / 2500.f); } };
      auto hat = [&](int a) { float pv = 0; for (int i = 0; i < 2500 && a + i < N; i++) { float n = U(rng); float h = n - pv; pv = n; x[a + i] += 0.35f * h * std::exp(-i / 500.f); } };
      kick(0); kick((int)(2 * spb)); snare((int)(1 * spb)); snare((int)(3 * spb)); for (int k = 0; k < 4; k++) hat((int)((k + 0.5f) * spb));
      Opts o; o.lenBeats = 4.f; o.grid = 0.25f; auto v = drums(x.data(), nullptr, N, sr, o);
      int nk = 0, ns = 0, nh = 0; for (auto& n : v) { printf("  drum %d @%.2f vel %d\n", n.pitch, n.start, n.vel); if (n.pitch == 36) nk++; if (n.pitch == 38) ns++; if (n.pitch == 42) nh++; }
      CK(nk == 2 && ns == 2 && nh == 4, "kick 2 / snare 2 / hat 4");
      for (auto& n : v) { if (n.pitch == 36) CK(std::fabs(n.start - 0.f) < 0.3f || std::fabs(n.start - 2.f) < 0.3f, "kick positions"); if (n.pitch == 38) CK(std::fabs(n.start - 1.f) < 0.3f || std::fabs(n.start - 3.f) < 0.3f, "snare positions"); } }
    printf(fails ? "FAILED\n" : "ALL OK\n"); return fails;
}
