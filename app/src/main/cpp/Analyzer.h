// Analyzer.h - измерения мастера в аудио-потоке: LUFS (BS.1770 K-weighting, momentary / short-term / integrated),
// True Peak (4x интерполяция), кольцевой буфер для осциллографа / векторскопа / FFT. Без аллокаций, только atomics.
#pragma once
#include <atomic>
#include <cmath>
#include <cstring>

namespace mdaw {

struct Analyzer {
    static constexpr int N = 16384;            // кольцо для scope/FFT
    static constexpr int BLOCK = 4800;         // 100 мс при 48 кГц
    static constexpr int MAXW = 36000;         // окон 400 мс (шаг 100 мс) ~ 1 час
    float ring[2][N]; std::atomic<int> w{0};
    // K-weighting (коэффициенты BS.1770-4 для 48 кГц)
    struct Bq { double b0, b1, b2, a1, a2, z1 = 0, z2 = 0;
        double p(double x) { double y = b0 * x + z1; z1 = b1 * x - a1 * y + z2; z2 = b2 * x - a2 * y; return y; } };
    Bq sh[2], hp[2];
    double blockSum = 0; int blockCnt = 0;
    double blocks[30]; int nb = 0;              // последние 3 секунды по 100 мс
    float win[MAXW]; std::atomic<int> nWin{0};  // 400-мс окна (power), для integrated
    std::atomic<float> momentary{-120.f}, shortTerm{-120.f}, truePeakDb{-120.f};
    float prev[2][3] = {{0, 0, 0}, {0, 0, 0}};
    // ---- расширенные измерения (MiniMeters-подобные): пики/RMS по каналам, корреляция, колонки waveform, захват последних секунд
    static constexpr int COL = 480;            // 10 мс на колонку waveform
    static constexpr int WCOLS = 2048;         // ~20 с истории
    struct Col { float mn, mx, lo, mid, hi; };
    Col cols[WCOLS]; std::atomic<int> wcol{0};
    double cMin = 1e9, cMax = -1e9, cLo = 0, cMid = 0, cHi = 0; int cCnt = 0; float lp1 = 0.f, lp2 = 0.f;
    double sLL = 0, sRR = 0, sLR = 0, pkL = 0, pkR = 0; int sCnt = 0;
    std::atomic<float> rmsL{-120.f}, rmsR{-120.f}, peakL{-120.f}, peakR{-120.f}, corr{0.f}, maxPeakL{-120.f}, maxPeakR{-120.f};
    // захват: UI-поток один раз выделяет буфер (capLen кадров, кольцевой), аудио-поток только пишет
    std::atomic<float*> cap{nullptr}; std::atomic<int> capLen{0}; std::atomic<long long> capPos{0};

    Analyzer() { for (int c = 0; c < 2; c++) {
            sh[c] = {1.53512485958697, -2.69169618940638, 1.19839281085285, -1.69065929318241, 0.73248077421585};
            hp[c] = {1.0, -2.0, 1.0, -1.99004745483398, 0.99007225036621}; }
        std::memset(ring, 0, sizeof(ring)); std::memset(blocks, 0, sizeof(blocks)); std::memset(win, 0, sizeof(win)); }

    void reset() { maxPeakL.store(-120.f); maxPeakR.store(-120.f); nWin.store(0); nb = 0; blockSum = 0; blockCnt = 0; truePeakDb.store(-120.f); momentary.store(-120.f); shortTerm.store(-120.f); }

    static float lufs(double ms) { return ms > 1e-12 ? (float)(-0.691 + 10.0 * std::log10(ms)) : -120.f; }

    void push(const float* l, const float* r, int n) {
        int wp = w.load(std::memory_order_relaxed); float tp = 0.f;
        float* cb = cap.load(std::memory_order_acquire); int cl = capLen.load(std::memory_order_relaxed);
        long long cp = capPos.load(std::memory_order_relaxed);
        for (int i = 0; i < n; i++) {
            if (cb) { long long q = (cp + i) % cl; cb[2 * q] = l[i]; cb[2 * q + 1] = r[i]; }
            { float a = l[i], b = r[i], m = 0.5f * (a + b);
              sLL += (double)a * a; sRR += (double)b * b; sLR += (double)a * b; pkL = std::fmax(pkL, std::fabs(a)); pkR = std::fmax(pkR, std::fabs(b));
              if (++sCnt >= BLOCK) { auto db = [](double x) { return x > 1e-9 ? (float)(20.0 * std::log10(x)) : -120.f; };
                  rmsL.store(db(std::sqrt(sLL / sCnt))); rmsR.store(db(std::sqrt(sRR / sCnt))); peakL.store(db(pkL)); peakR.store(db(pkR));
                  if (db(pkL) > maxPeakL.load()) maxPeakL.store(db(pkL)); if (db(pkR) > maxPeakR.load()) maxPeakR.store(db(pkR));
                  double den = std::sqrt(sLL * sRR); corr.store(den > 1e-12 ? (float)(sLR / den) : 0.f);
                  sLL = sRR = sLR = pkL = pkR = 0; sCnt = 0; }
              lp1 += 0.0258f * (m - lp1); lp2 += 0.2295f * (m - lp2);
              float lo = lp1, md = lp2 - lp1, hi = m - lp2;
              cMin = std::fmin(cMin, m); cMax = std::fmax(cMax, m); cLo += lo * lo; cMid += md * md; cHi += hi * hi;
              if (++cCnt >= COL) { int c = wcol.load(std::memory_order_relaxed);
                  cols[c & (WCOLS - 1)] = {(float)cMin, (float)cMax, (float)std::sqrt(cLo / cCnt), (float)std::sqrt(cMid / cCnt), (float)std::sqrt(cHi / cCnt)};
                  wcol.store(c + 1, std::memory_order_release); cMin = 1e9; cMax = -1e9; cLo = cMid = cHi = 0; cCnt = 0; } }
            ring[0][(wp + i) & (N - 1)] = l[i]; ring[1][(wp + i) & (N - 1)] = r[i];
            double a = hp[0].p(sh[0].p(l[i])), b = hp[1].p(sh[1].p(r[i]));
            blockSum += a * a + b * b;
            if (++blockCnt >= BLOCK) {
                double ms = blockSum / blockCnt; blockSum = 0; blockCnt = 0;
                if (nb < 30) blocks[nb++] = ms; else { std::memmove(blocks, blocks + 1, sizeof(double) * 29); blocks[29] = ms; }
                if (nb >= 4) { double s = 0; for (int k = nb - 4; k < nb; k++) s += blocks[k]; s /= 4.0;
                    momentary.store(lufs(s)); int c = nWin.load(); if (c < MAXW) { win[c] = (float)s; nWin.store(c + 1); } }
                if (nb >= 30) { double s = 0; for (int k = 0; k < 30; k++) s += blocks[k]; shortTerm.store(lufs(s / 30.0)); }
            }
            // true peak: 4x Catmull-Rom между предыдущими отсчётами
            const float* ch[2] = {l, r};
            for (int c = 0; c < 2; c++) {
                float x0 = prev[c][0], x1 = prev[c][1], x2 = prev[c][2], x3 = ch[c][i];
                tp = std::fmax(tp, std::fabs(x2));
                for (int k = 1; k < 4; k++) { float t = k * 0.25f;
                    float v = 0.5f * ((2.f * x1) + (-x0 + x2) * t + (2.f * x0 - 5.f * x1 + 4.f * x2 - x3) * t * t + (-x0 + 3.f * x1 - 3.f * x2 + x3) * t * t * t);
                    // интерполяция между x1 и x2
                    tp = std::fmax(tp, std::fabs(v)); }
                prev[c][0] = x1; prev[c][1] = x2; prev[c][2] = x3;
            }
        }
        if (cb) capPos.store(cp + n, std::memory_order_release);
        w.store((wp + n) & (N - 1), std::memory_order_release);
        if (tp > 1e-6f) { float db = 20.f * std::log10(tp); if (db > truePeakDb.load()) truePeakDb.store(db); }
    }

    // UI-поток: integrated loudness с абсолютным (-70) и относительным (-10 LU) гейтом
    float integrated() const {
        int n = nWin.load(); if (n < 1) return -120.f;
        double s = 0; int c = 0;
        for (int i = 0; i < n; i++) if (lufs(win[i]) > -70.f) { s += win[i]; c++; }
        if (!c) return -120.f;
        float rel = lufs(s / c) - 10.f; s = 0; c = 0;
        for (int i = 0; i < n; i++) if (lufs(win[i]) > rel) { s += win[i]; c++; }
        return c ? lufs(s / c) : -120.f;
    }
    // UI-поток: последние n отсчётов (старые -> новые)
    void copy(float* l, float* r, int n) const {
        if (n > N) n = N; int wp = w.load(std::memory_order_acquire);
        for (int i = 0; i < n; i++) { int idx = (wp - n + i) & (N - 1); l[i] = ring[0][idx]; r[i] = ring[1][idx]; }
    }
};

}  // namespace mdaw
