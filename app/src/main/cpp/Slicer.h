#pragma once
// Slicer.h - нарезка аудио на слайсы: по транзиентам, по сетке долей, на равные регионы.
// Работает только в UI-потоке (использует std::vector). Результат - позиции начала слайсов в кадрах, по возрастанию, первая = 0.
#include <algorithm>
#include <cmath>
#include <vector>

namespace mdaw { namespace slicer {

constexpr int MAX_SLICES = 64;
enum Mode { TRANSIENT = 0, BEAT_1_4 = 1, BEAT_1_8 = 2, BEAT_1_16 = 3, REGIONS = 4 };

static inline std::vector<int> finalize(std::vector<int> p, int frames, int minGap) {
    std::sort(p.begin(), p.end()); std::vector<int> o; o.push_back(0);
    for (int x : p) if (x > o.back() + minGap && x < frames - minGap) o.push_back(x);
    return o;
}
/** Оставляет не более MAX_SLICES самых сильных точек (strength[i] - сила i-й точки), сохраняя нулевую. */
static inline std::vector<int> limit(const std::vector<int>& p, const std::vector<float>& strength) {
    if ((int)p.size() <= MAX_SLICES) return p;
    std::vector<int> idx; for (int i = 1; i < (int)p.size(); i++) idx.push_back(i);
    std::sort(idx.begin(), idx.end(), [&](int a, int b) { return strength[a] > strength[b]; });
    idx.resize(MAX_SLICES - 1); std::sort(idx.begin(), idx.end());
    std::vector<int> o; o.push_back(0); for (int i : idx) o.push_back(p[i]); return o;
}

/** sens 0..1: чем больше, тем больше слайсов (чувствительнее). framesPerBeat нужен для сеточных режимов; param - число регионов для REGIONS. */
static inline std::vector<int> slice(const float* l, const float* r, int frames, int sr, int mode, int param, float framesPerBeat, float sens) {
    std::vector<int> out; if (!l || frames < 64) { out.push_back(0); return out; }
    if (mode == BEAT_1_4 || mode == BEAT_1_8 || mode == BEAT_1_16) {
        double div = mode == BEAT_1_4 ? 1.0 : mode == BEAT_1_8 ? 0.5 : 0.25; double step = std::max(32.0, framesPerBeat * div);
        while (frames / step > MAX_SLICES) step *= 2.0;
        std::vector<int> p; for (double x = 0; x < frames - 32; x += step) p.push_back((int)std::lround(x));
        return finalize(p, frames, 16);
    }
    if (mode == REGIONS) {
        int n = std::max(2, std::min(MAX_SLICES, param)); std::vector<int> p; for (int i = 0; i < n; i++) p.push_back((int)((long long)frames * i / n));
        return finalize(p, frames, 16);
    }
    // ---- транзиенты: огибающая энергии первой разности (подчёркивает атаки) + адаптивный порог
    const int hop = 256, win = 512; int nb = (frames - win) / hop; if (nb < 8) { out.push_back(0); return out; }
    std::vector<float> env(nb), flux(nb, 0.f);
    for (int b = 0; b < nb; b++) {
        double e = 0; int s = b * hop; float pv = 0.5f * (l[s] + (r ? r[s] : l[s]));
        for (int i = 1; i < win; i++) { float v = 0.5f * (l[s + i] + (r ? r[s + i] : l[s + i])); float d = v - pv; pv = v; e += d * d; }
        env[b] = (float)std::sqrt(e / win);
    }
    const int back = 6;
    for (int b = 1; b < nb; b++) {
        double m = 0; int c = 0; for (int k = std::max(0, b - back); k < b; k++) { m += env[k]; c++; }
        m /= std::max(1, c); flux[b] = std::max(0.f, env[b] - (float)m);
    }
    double mean = 0, var = 0; for (float f : flux) mean += f; mean /= nb; for (float f : flux) var += (f - mean) * (f - mean); double sd = std::sqrt(var / nb);
    float sensC = std::max(0.f, std::min(1.f, sens)); double thr = mean + (2.6 - 2.3 * sensC) * sd;
    double mx = 0; for (float f : flux) mx = std::max(mx, (double)f); thr = std::max(thr, mx * (0.30 - 0.22 * sensC));
    int minDist = std::max(1, (int)(0.06 * sr / hop));
    std::vector<int> pts; std::vector<float> st; pts.push_back(0); st.push_back(1e9f);
    int last = -minDist * 2;
    for (int b = 1; b < nb - 1; b++) {
        if (flux[b] >= thr && flux[b] >= flux[b - 1] && flux[b] >= flux[b + 1] && b - last >= minDist) {
            int a = b; while (a > std::max(1, b - 6) && env[a - 1] < env[a]) a--;   // откат к началу подъёма атаки
            int pos = std::max(0, a * hop - hop / 2);
            pts.push_back(pos); st.push_back(flux[b]); last = b;
        }
    }
    // сортировка по позиции с переносом силы
    std::vector<int> idx(pts.size()); for (size_t i = 0; i < idx.size(); i++) idx[i] = (int)i;
    std::sort(idx.begin(), idx.end(), [&](int a, int b) { return pts[a] < pts[b]; });
    std::vector<int> sp; std::vector<float> ss; for (int i : idx) { if (!sp.empty() && pts[i] <= sp.back() + hop) continue; sp.push_back(pts[i]); ss.push_back(st[i]); }
    return limit(sp, ss);
}

}}  // namespace mdaw::slicer
