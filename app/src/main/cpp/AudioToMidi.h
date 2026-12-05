#pragma once
// AudioToMidi.h - превращает аудио (напетая мелодия, битбокс, стук) в ноты. Работает только в UI-потоке (использует std::vector).
// Мелодия: огибающая + автокорреляционный детектор высоты тона (pitchHz) по прореженному сигналу, медианное сглаживание, сегментация
//          по смене ноты и повторной атаке, опциональная привязка к гамме и квантование.
// Ударные: поиск транзиентов (Slicer.h), классификация окна 40 мс после атаки по спектральному центроиду и доле низких частот:
//          Kick (36), Snare (38), Hi-Hat (42).
#include <algorithm>
#include <cmath>
#include <vector>
#include "Meters.h"
#include "Slicer.h"

namespace mdaw { namespace a2m {

struct Note { float start, len; int pitch, vel; };          // start/len в долях от начала клипа
struct Opts {
    float lenBeats = 4.f;      // длина клипа в долях (всё аудио отображается на [0, lenBeats])
    float sens = 0.5f;         // 0..1: чувствительность (порог громкости и поиск атак)
    float grid = 0.25f;        // сетка квантования в долях (0 - без квантования)
    int scaleMask = 0;         // 12-битная маска допустимых нот (0 - не притягивать)
    int minPitch = 36, maxPitch = 96;
};

static inline float medianOf(float* a, int n) { std::sort(a, a + n); return a[n / 2]; }

static inline int snapToMask(int pitch, int mask) {
    if (!mask) return pitch;
    for (int d = 0; d <= 6; d++) { int a = pitch - d, b = pitch + d; if (a >= 0 && (mask >> (((a % 12) + 12) % 12) & 1)) return a; if (b <= 127 && (mask >> (b % 12) & 1)) return b; }
    return pitch;
}
static inline void quantize(std::vector<Note>& v, float grid, float lenBeats) {
    if (v.empty()) return;
    std::sort(v.begin(), v.end(), [](const Note& a, const Note& b) { return a.start < b.start; });
    if (grid > 0.f) for (Note& n : v) { float s = std::round(n.start / grid) * grid; float e = std::round((n.start + n.len) / grid) * grid; n.start = s; n.len = std::max(grid, e - s); }
    // убираем наложение: нота не длиннее расстояния до следующей; дубликаты на одной позиции - оставляем громкую
    std::vector<Note> o;
    for (const Note& n : v) { if (!o.empty() && std::fabs(o.back().start - n.start) < 1e-4f && o.back().pitch == n.pitch) { if (n.vel > o.back().vel) o.back() = n; continue; }
        if (!o.empty() && o.back().start + o.back().len > n.start) o.back().len = std::max(0.0625f, n.start - o.back().start); o.push_back(n); }
    for (Note& n : o) if (n.start + n.len > lenBeats) n.len = std::max(0.0625f, lenBeats - n.start);
    o.erase(std::remove_if(o.begin(), o.end(), [&](const Note& n) { return n.start >= lenBeats - 1e-4f; }), o.end());
    v.swap(o);
}

static inline void toMono(const float* l, const float* r, int frames, std::vector<float>& m) {
    m.resize(frames); for (int i = 0; i < frames; i++) m[i] = r ? 0.5f * (l[i] + r[i]) : l[i];
}

/** Мелодия: одна нота за раз (монофонически). */
static inline std::vector<Note> melody(const float* l, const float* r, int frames, int sr, const Opts& op) {
    std::vector<Note> out; if (!l || frames < 4096) return out;
    const int D = 4; const int nd = frames / D; std::vector<float> m; toMono(l, r, frames, m);
    std::vector<float> d(nd); for (int i = 0; i < nd; i++) { float s = 0; for (int k = 0; k < D; k++) s += m[i * D + k]; d[i] = s / D; }
    const float sr2 = (float)sr / D; const int win = 1024, hop = 256; const int nf = (nd - win) / hop; if (nf < 4) return out;
    std::vector<float> midi(nf, 0.f), rmsDb(nf, -120.f); float peak = -120.f;
    for (int f = 0; f < nf; f++) {
        const float* x = d.data() + f * hop; double e = 0; for (int i = 0; i < win; i++) e += (double)x[i] * x[i];
        float db = e > 1e-12 ? (float)(10.0 * std::log10(e / win)) : -120.f; rmsDb[f] = db; peak = std::max(peak, db);
    }
    const float gate = peak - (50.f - 25.f * std::max(0.f, std::min(1.f, op.sens)));      // чем выше sens, тем ниже порог (до -75 дБ от пика)
    for (int f = 0; f < nf; f++) {
        if (rmsDb[f] < gate) continue;
        float hz = meters::pitchHz(d.data() + f * hop, win, sr2); if (hz < 40.f || hz > 2100.f) continue;
        midi[f] = (float)(69.0 + 12.0 * std::log2(hz / 440.0));
    }
    // медиана по 5 кадрам (убирает одиночные октавные ошибки), только по озвученным
    std::vector<float> sm(nf, 0.f);
    for (int f = 0; f < nf; f++) { float t[5]; int c = 0; for (int k = -2; k <= 2; k++) { int g = f + k; if (g >= 0 && g < nf && midi[g] > 0) t[c++] = midi[g]; } if (midi[f] > 0 && c >= 3) sm[f] = medianOf(t, c); }
    const float frameBeats = (float)hop * D / sr / ((float)frames / sr) * op.lenBeats;      // долей на кадр
    struct Seg { int a, b; int pitch; float lvl; };
    std::vector<Seg> segs; int f = 0;
    while (f < nf) {
        if (sm[f] <= 0) { f++; continue; }
        int a = f; int cur = (int)std::lround(sm[f]); float minDb = rmsDb[f]; int b = f + 1;
        while (b < nf && sm[b] > 0) {
            int p = (int)std::lround(sm[b]); if (std::abs(p - cur) >= 1 && std::fabs(sm[b] - sm[b - 1]) > 0.35f) { int k = b; int same = 0; while (k < nf && sm[k] > 0 && (int)std::lround(sm[k]) == p && same < 3) { same++; k++; } if (same >= 3) break; }
            if (rmsDb[b] > minDb + 6.f && rmsDb[b - 1] <= rmsDb[b]) { if (b - a >= 4 && rmsDb[b] > rmsDb[std::max(a, b - 3)] + 4.f) break; }   // повторная атака той же ноты
            minDb = std::min(minDb, rmsDb[b]); b++;
        }
        Seg s{a, b, 0, -120.f}; float tmp[4096]; int c = 0; for (int k = a; k < b && c < 4096; k++) { tmp[c++] = sm[k]; s.lvl = std::max(s.lvl, rmsDb[k]); }
        if (c > 0) { s.pitch = (int)std::lround(medianOf(tmp, c)); segs.push_back(s); }
        f = b;
    }
    const int minFrames = std::max(2, (int)std::lround(0.06f * sr2 / hop * D));      // не короче ~60 мс
    for (const Seg& s : segs) {
        if (s.b - s.a < minFrames) continue;
        int p = s.pitch; while (p < op.minPitch) p += 12; while (p > op.maxPitch) p -= 12; p = snapToMask(p, op.scaleMask);
        int vel = (int)std::lround(55.f + 65.f * std::max(0.f, std::min(1.f, (s.lvl - (peak - 40.f)) / 40.f)));
        out.push_back({s.a * frameBeats, (s.b - s.a) * frameBeats, p, std::max(40, std::min(127, vel))});
    }
    quantize(out, op.grid, op.lenBeats); return out;
}

/** Ударные: Kick 36 / Snare 38 / Hi-Hat 42. */
static inline std::vector<Note> drums(const float* l, const float* r, int frames, int sr, const Opts& op) {
    std::vector<Note> out; if (!l || frames < 2048) return out;
    std::vector<float> m; toMono(l, r, frames, m);
    float gmax = 0; for (int i = 0; i < frames; i++) gmax = std::max(gmax, std::fabs(m[i]));
    if (gmax < 1e-5f) return out;
    const int W = 1024; std::vector<std::complex<float>> buf(W);
    // огибающая RMS (окно 256, шаг 128) в дБ; атака = рост над средним предыдущих 6 кадров (ловит и низкие удары без щелчка)
    const int eh = 128, ew = 256; const int ne = (frames - ew) / eh; if (ne < 8) return out;
    std::vector<float> db(ne); float dbMax = -120.f;
    for (int b = 0; b < ne; b++) { double e = 0; for (int i = 0; i < ew; i++) e += (double)m[b * eh + i] * m[b * eh + i]; db[b] = e > 1e-14 ? (float)(10.0 * std::log10(e / ew)) : -120.f; dbMax = std::max(dbMax, db[b]); }
    const float thr = 9.f - 5.f * std::max(0.f, std::min(1.f, op.sens)); const int minDist = std::max(1, (int)(0.05f * sr / eh));
    std::vector<int> pts; int last = -minDist * 2;
    if (db[0] > dbMax - 12.f && db[0] > -60.f) { pts.push_back(0); last = 0; }
    { float mx0 = -120.f; for (int k = 0; k < std::min(ne, 6); k++) mx0 = std::max(mx0, db[k]); if (mx0 > dbMax - 12.f) { pts.push_back(0); last = 0; } }   // звук начинается с первого кадра
    for (int b = 1; b < ne - 1; b++) {
        float mean = 0; int c = 0; for (int k = std::max(0, b - 6); k < b; k++) { mean += db[k]; c++; } mean /= std::max(1, c);
        float up = db[b] - mean;
        if (up >= thr && db[b] > dbMax - 40.f && db[b] >= db[b - 1] && db[b] >= db[b + 1] - 1.f && b - last >= minDist) {
            int a = b; while (a > 0 && db[a - 1] < db[a] - 0.5f && b - a < 6) a--; if (pts.empty() || a * eh > pts.back()) pts.push_back(a * eh); last = b; }
    }
    for (size_t k = 0; k < pts.size(); k++) {
        int p = pts[k]; if (p + W >= frames) continue;
        // окно начинается чуть позже атаки (20 мс назад - чтобы захватить тело удара)
        int s0 = std::max(0, p - 64); if (s0 + W > frames) s0 = frames - W;
        float pk = 0; for (int i = 0; i < W; i++) { buf[i] = std::complex<float>(m[s0 + i] * (0.5f - 0.5f * std::cos(2.f * (float)meters::PI * i / (W - 1))), 0.f); pk = std::max(pk, std::fabs(m[s0 + i])); }
        meters::fft(buf); double sum = 0, wsum = 0, low = 0, high = 0; const double binHz = (double)sr / W;
        for (int b = 1; b < W / 2; b++) { double e = std::norm(buf[b]); double hz = b * binHz; sum += e; wsum += e * hz; if (hz < 250) low += e; if (hz > 5000) high += e; }
        if (sum <= 0) continue; double cen = wsum / sum, lr = low / sum, hr = high / sum;
        if (getenv("A2M_DEBUG")) printf("  onset %d cen %.0f lr %.2f hr %.2f\n", p, cen, lr, hr);
        int pitch = (lr > 0.45 || cen < 500) ? 36 : (cen > 6500 || hr > 0.55) ? 42 : 38;
        float beat = (float)p / frames * op.lenBeats; float vel = 50.f + 77.f * std::min(1.f, pk / gmax);
        out.push_back({beat, pitch == 42 ? 0.125f : 0.25f, pitch, (int)std::lround(vel)});
    }
    quantize(out, op.grid, op.lenBeats); return out;
}

}}  // namespace mdaw::a2m
