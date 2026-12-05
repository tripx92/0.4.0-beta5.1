#pragma once
// Meters.h - UI-поток: спектр (FFT, L/R/M/S, наклон, сглаживание, пик-холд, самая громкая частота), целевая кривая,
// осциллограф с определением высоты тона, векторскоп (Scaled/Linear/Lissajous, цвет по полосам), LRA, запись WAV.
// Идеи панелей вдохновлены обзором MiniMeters; код собственный.
#include <algorithm>
#include <cmath>
#include <complex>
#include <cstdio>
#include <cstdint>
#include <cstring>
#include <vector>
#include "Analyzer.h"

namespace mdaw { namespace meters {

constexpr int FFT_N = 4096, NB = 256;                 // размер FFT и число логарифмических полос 20 Гц - 20 кГц
constexpr double PI = 3.14159265358979323846;

static inline void fft(std::vector<std::complex<float>>& a) {
    int n = (int)a.size();
    for (int i = 1, j = 0; i < n; i++) { int bit = n >> 1; for (; j & bit; bit >>= 1) j ^= bit; j ^= bit; if (i < j) std::swap(a[i], a[j]); }
    for (int len = 2; len <= n; len <<= 1) {
        float ang = -2.f * (float)PI / len; std::complex<float> wl(std::cos(ang), std::sin(ang));
        for (int i = 0; i < n; i += len) { std::complex<float> w(1, 0);
            for (int j = 0; j < len / 2; j++) { auto u = a[i + j], v = a[i + j + len / 2] * w; a[i + j] = u + v; a[i + j + len / 2] = u - v; w *= wl; } }
    }
}
static inline float bandFreq(float pos01) { return 20.f * std::pow(1000.f, pos01); }   // 20 .. 20000
static inline const char* noteName(float hz, int* cents) {
    static const char* N[12] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
    if (hz < 16.f) { if (cents) *cents = 0; return "-"; }
    double m = 69.0 + 12.0 * std::log2(hz / 440.0); int r = (int)std::lround(m); if (cents) *cents = (int)std::lround((m - r) * 100.0);
    return N[((r % 12) + 12) % 12];
}

struct Spectrum {
    // настройки
    int channel = 0;            // 0 = L+R (моно-сумма), 1 = L, 2 = R, 3 = M, 4 = S
    float slopeDb = 4.5f;       // компенсация наклона, дБ/окт относительно 1 кГц
    float attack = 0.6f, release = 0.12f, holdFall = 0.4f;   // коэффициенты сглаживания за кадр, падение пика дБ за кадр
    float range = 90.f;         // динамический диапазон дисплея
    // состояние
    float cur[NB], peak[NB], avg[NB]; double avgN = 0;
    float loudHz = 0, loudDb = -120; std::vector<float> win; float sr = 48000.f;
    std::vector<std::complex<float>> buf;
    Spectrum() : buf(FFT_N) { win.resize(FFT_N); for (int i = 0; i < FFT_N; i++) win[i] = 0.5f - 0.5f * std::cos(2.0 * PI * i / (FFT_N - 1));
        for (int i = 0; i < NB; i++) { cur[i] = peak[i] = avg[i] = -120.f; } }
    void clearPeaks() { for (int i = 0; i < NB; i++) peak[i] = -120.f; }
    void resetAvg() { for (int i = 0; i < NB; i++) avg[i] = 0; avgN = 0; }

    /** Один кадр: берёт сигнал из l/r (FFT_N отсчётов), обновляет cur/peak/avg и самую громкую частоту. */
    void process(const float* l, const float* r) {
        for (int i = 0; i < FFT_N; i++) { float a = l[i], b = r[i], v;
            switch (channel) { case 1: v = a; break; case 2: v = b; break; case 3: v = 0.5f * (a + b); break; case 4: v = 0.5f * (a - b); break; default: v = 0.5f * (a + b); }
            buf[i] = std::complex<float>(v * win[i], 0.f); }
        fft(buf);
        const int H = FFT_N / 2; float mag[H]; const float norm = 4.f / FFT_N;   // Hann: амплитуда синуса 1.0 -> 0 дБ
        for (int k = 0; k < H; k++) mag[k] = std::abs(buf[k]) * norm;
        float bestDb = -200; int bestK = 1;
        for (int b = 0; b < NB; b++) {
            float f0 = bandFreq((float)b / NB), f1 = bandFreq((float)(b + 1) / NB);
            float k0 = f0 * FFT_N / sr, k1 = f1 * FFT_N / sr; float m;
            if (k1 - k0 < 1.f) { float kc = 0.5f * (k0 + k1); int i0 = std::min(H - 2, (int)kc); float fr = kc - i0; m = mag[i0] * (1 - fr) + mag[i0 + 1] * fr; }
            else { int i0 = std::max(1, (int)std::ceil(k0)), i1 = std::min(H - 1, (int)std::floor(k1)); float mx = 0; for (int k = i0; k <= i1; k++) mx = std::max(mx, mag[k]); m = mx; }
            float fc = std::sqrt(f0 * f1); float db = 20.f * std::log10(std::max(m, 1e-7f)) + slopeDb * std::log2(fc / 1000.f);
            float a = db > cur[b] ? attack : release; cur[b] += (db - cur[b]) * a;
            peak[b] = std::max(cur[b], peak[b] - holdFall);
            avg[b] = (float)((avg[b] * avgN + db) / (avgN + 1));
        }
        avgN = std::min(avgN + 1, 600.0);
        for (int k = 2; k < H - 1; k++) { float db = 20.f * std::log10(std::max(mag[k], 1e-7f)); if (db > bestDb && mag[k] >= mag[k - 1] && mag[k] >= mag[k + 1]) { bestDb = db; bestK = k; } }
        if (bestDb > -80.f) { float a = std::log(std::max(mag[bestK - 1], 1e-9f)), b = std::log(std::max(mag[bestK], 1e-9f)), c = std::log(std::max(mag[bestK + 1], 1e-9f));
            float den = a - 2 * b + c; float d = std::fabs(den) > 1e-9f ? 0.5f * (a - c) / den : 0.f; d = std::max(-0.5f, std::min(0.5f, d));
            loudHz = (bestK + d) * sr / FFT_N; loudDb = bestDb; }
        else { loudHz = 0; loudDb = -120; }
    }
};

/** Целевая кривая: усреднённый спектр PCM (моно), вычислен в NB логарифмических полосах, нормирован так, что среднее = 0 дБ. */
static inline void targetFromPcm(const float* pcm, int n, float sr, float slopeDb, float* out) {
    Spectrum sp; sp.sr = sr; sp.slopeDb = slopeDb; sp.attack = 1.f; sp.release = 1.f; sp.holdFall = 0;
    std::vector<float> a(FFT_N); int hop = FFT_N / 2; sp.channel = 0; int frames = 0;
    double acc[NB] = {0};
    for (int s = 0; s + FFT_N <= n && frames < 4000; s += hop) {
        for (int i = 0; i < FFT_N; i++) a[i] = pcm[s + i];
        float e = 0; for (int i = 0; i < FFT_N; i++) e += a[i] * a[i]; if (e / FFT_N < 1e-8f) continue;
        sp.process(a.data(), a.data()); for (int b = 0; b < NB; b++) acc[b] += std::pow(10.0, sp.cur[b] / 10.0); frames++;
    }
    if (!frames) { for (int b = 0; b < NB; b++) out[b] = 0; return; }
    double mean = 0; for (int b = 0; b < NB; b++) { acc[b] = 10.0 * std::log10(acc[b] / frames + 1e-20); mean += acc[b]; } mean /= NB;
    for (int b = 0; b < NB; b++) out[b] = (float)(acc[b] - mean);
}

// ---------- осциллограф ----------
/** Автокорреляция: частота основного тона по mono-сигналу (0 если не найдена). */
static inline float pitchHz(const float* x, int n, float sr) {
    int minLag = (int)(sr / 2000.f), maxLag = std::min(n / 2, (int)(sr / 40.f)); if (maxLag <= minLag + 2) return 0;
    double e0 = 0; for (int i = 0; i < n - maxLag; i++) e0 += (double)x[i] * x[i]; if (e0 < 1e-6) return 0;
    std::vector<double> r(maxLag + 1);
    for (int lag = minLag - 1; lag <= maxLag; lag++) { double s = 0, e1 = 0; for (int i = 0; i < n - maxLag; i++) { s += (double)x[i] * x[i + lag]; e1 += (double)x[i + lag] * x[i + lag]; }
        r[lag] = s / std::sqrt(e0 * e1 + 1e-12); }
    int best = -1; double bv = 0.55;   // порог: первый уверенный пик
    for (int lag = minLag; lag < maxLag; lag++) if (r[lag] > bv && r[lag] >= r[lag - 1] && r[lag] >= r[lag + 1]) { best = lag; bv = r[lag]; break; }
    if (best < 0) return 0;
    double a = r[best - 1], b = r[best], c = r[best + 1], den = a - 2 * b + c; double d = std::fabs(den) > 1e-12 ? 0.5 * (a - c) / den : 0;
    return (float)(sr / (best + d));
}
/** Окно осциллографа: если periods > 0 и найден тон - показывает ровно столько периодов, выровненных по росту через ноль; иначе окно winLen отсчётов. */
static inline float scopeWindow(const float* l, const float* r, int avail, float sr, int pointsOut, int winLen, float periods, bool track, float* outL, float* outR, float* hz) {
    std::vector<float> m(avail); for (int i = 0; i < avail; i++) m[i] = 0.5f * (l[i] + r[i]);
    float f = track ? pitchHz(m.data() + std::max(0, avail - 4096), std::min(avail, 4096), sr) : 0.f; if (hz) *hz = f;
    int len = (f > 0 && periods > 0) ? (int)std::min<float>(avail / 2.f, periods * sr / f) : winLen; len = std::max(32, std::min(len, avail / 2));
    int start = avail - len;
    int lim = std::max(0, avail - 2 * len); for (int i = avail - len - 1; i > lim && i > 0; i--) if (m[i - 1] < 0 && m[i] >= 0) { start = i; break; }
    if (start + len > avail) start = avail - len;
    for (int p = 0; p < pointsOut; p++) { float pos = (float)p * (len - 1) / (pointsOut - 1); int i0 = (int)pos; float fr = pos - i0; int i1 = std::min(avail - 1, start + i0 + 1);
        outL[p] = l[start + i0] * (1 - fr) + l[i1] * fr; outR[p] = r[start + i0] * (1 - fr) + r[i1] * fr; }
    return (float)len / sr;
}

// ---------- векторскоп ----------
/** mode: 0 = Scaled (логарифмическое растяжение радиуса), 1 = Linear, 2 = Lissajous (L по X, R по Y). band: 0 низ, 1 середина, 2 верх (для окраски). */
static inline void vectorPoints(const float* l, const float* r, int n, int mode, float* xs, float* ys, uint8_t* band) {
    float lp1 = 0, lp2 = 0;
    for (int i = 0; i < n; i++) {
        float a = l[i], b = r[i], m = 0.5f * (a + b); lp1 += 0.0258f * (m - lp1); lp2 += 0.2295f * (m - lp2);
        float lo = std::fabs(lp1), md = std::fabs(lp2 - lp1), hi = std::fabs(m - lp2); band[i] = (lo >= md && lo >= hi) ? 0 : (md >= hi ? 1 : 2);
        float x, y;
        if (mode == 2) { x = a; y = b; } else { x = (a - b) * 0.70710678f; y = (a + b) * 0.70710678f; }   // M по вертикали, S по горизонтали
        if (mode == 0) { float rad = std::sqrt(x * x + y * y); if (rad > 1e-6f) { float k = std::min(1.f, (20.f * std::log10(rad) + 60.f) / 60.f); k = std::max(0.f, k) / rad; x *= k; y *= k; } }
        xs[i] = std::max(-1.f, std::min(1.f, x)); ys[i] = std::max(-1.f, std::min(1.f, y));
    }
}
/** Баланс (-1..1, + вправо) и ширина (0..1, доля боковой энергии) по последним n отсчётам. */
static inline void balanceWidth(const float* l, const float* r, int n, float* bal, float* width) {
    double el = 0, er = 0, em = 0, es = 0; for (int i = 0; i < n; i++) { el += (double)l[i] * l[i]; er += (double)r[i] * r[i]; double m = 0.5 * (l[i] + r[i]), s = 0.5 * (l[i] - r[i]); em += m * m; es += s * s; }
    *bal = (float)((er - el) / (er + el + 1e-12)); *width = (float)(es / (em + es + 1e-12));
}

// ---------- громкость ----------
/** LRA (LU): по 3-секундным окнам из 400-мс окон шагом 100 мс, гейты -70 и -20 LU, 10-95 процентили. */
static inline float loudnessRange(const Analyzer& an) {
    int n = an.nWin.load(); if (n < 40) return 0;
    std::vector<float> st; for (int i = 0; i + 27 <= n; i += 10) { double s = 0; for (int k = 0; k < 27; k++) s += an.win[i + k]; st.push_back(Analyzer::lufs(s / 27.0)); }
    std::vector<float> g; double p = 0; for (float v : st) if (v > -70.f) { g.push_back(v); p += std::pow(10.0, v / 10.0); }
    if (g.size() < 2) return 0; float rel = (float)(10.0 * std::log10(p / g.size())) - 20.f;
    std::vector<float> h; for (float v : g) if (v > rel) h.push_back(v); if (h.size() < 2) return 0;
    std::sort(h.begin(), h.end()); float lo = h[(size_t)(0.10 * (h.size() - 1))], hi = h[(size_t)(0.95 * (h.size() - 1))]; return hi - lo;
}

// ---------- запись ----------
/** Пишет последние `seconds` секунд захвата в 32-bit float WAV (стерео). Возвращает число записанных кадров или -1. */
static inline int saveCapture(const Analyzer& an, const char* path, float seconds, int sr) {
    float* cb = an.cap.load(); int cl = an.capLen.load(); long long tot = an.capPos.load(); if (!cb || cl <= 0 || tot <= 0) return -1;
    long long n = std::min<long long>({(long long)(seconds * sr), (long long)cl, tot}); FILE* f = std::fopen(path, "wb"); if (!f) return -1;
    auto w32 = [&](uint32_t v) { std::fwrite(&v, 4, 1, f); }; auto w16 = [&](uint16_t v) { std::fwrite(&v, 2, 1, f); };
    uint32_t bytes = (uint32_t)(n * 8);
    std::fwrite("RIFF", 1, 4, f); w32(36 + bytes); std::fwrite("WAVEfmt ", 1, 8, f); w32(16); w16(3); w16(2); w32(sr); w32(sr * 8); w16(8); w16(32); std::fwrite("data", 1, 4, f); w32(bytes);
    std::vector<float> tmp(2048 * 2);
    for (long long p = tot - n; p < tot;) { int c = (int)std::min<long long>(2048, tot - p); for (int i = 0; i < c; i++) { long long q = (p + i) % cl; tmp[2 * i] = cb[2 * q]; tmp[2 * i + 1] = cb[2 * q + 1]; }
        std::fwrite(tmp.data(), 8, c, f); p += c; }
    std::fclose(f); return (int)n;
}

}}  // namespace mdaw::meters
