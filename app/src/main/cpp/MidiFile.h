// MidiFile.h - генератор и разборщик Standard MIDI File (Type 1). Только стандартная библиотека.
// Дорожка 0 - служебная (темп, размер, название проекта); далее по одной MIDI-дорожке на трек проекта.
#pragma once
#include <cstdint>
#include <cmath>
#include <string>
#include <vector>
#include <algorithm>

namespace smf {
constexpr int PPQ = 480;
struct Note { int track; double start, len; int pitch, vel; };   // start/len в долях (четвертных)
struct Track { std::string name; int channel = 0; };
struct Song { double bpm = 120; int tsNum = 4, tsDen = 4; std::string title = "TreeDAW"; std::vector<Track> tracks; std::vector<Note> notes; };

inline void vlq(std::vector<uint8_t>& o, uint32_t v) {
    uint8_t b[5]; int n = 0; b[n++] = v & 0x7f; while (v >>= 7) b[n++] = (v & 0x7f) | 0x80;
    while (n) o.push_back(b[--n]);
}
inline void be32(std::vector<uint8_t>& o, uint32_t v) { for (int i = 3; i >= 0; i--) o.push_back((v >> (i * 8)) & 0xff); }
inline void be16(std::vector<uint8_t>& o, uint32_t v) { o.push_back((v >> 8) & 0xff); o.push_back(v & 0xff); }
inline void metaText(std::vector<uint8_t>& o, uint32_t dt, int type, const std::string& s) {
    vlq(o, dt); o.push_back(0xff); o.push_back((uint8_t)type); vlq(o, (uint32_t)s.size()); o.insert(o.end(), s.begin(), s.end());
}
inline void chunk(std::vector<uint8_t>& f, const std::vector<uint8_t>& body) { f.push_back('M'); f.push_back('T'); f.push_back('r'); f.push_back('k'); be32(f, (uint32_t)body.size()); f.insert(f.end(), body.begin(), body.end()); }

inline std::vector<uint8_t> build(const Song& s) {
    std::vector<uint8_t> f = { 'M', 'T', 'h', 'd' }; be32(f, 6); be16(f, 1); be16(f, (uint32_t)s.tracks.size() + 1); be16(f, PPQ);
    { // служебная дорожка
        std::vector<uint8_t> t; metaText(t, 0, 0x03, s.title);
        double bpm = std::max(1.0, std::min(1000.0, s.bpm)); uint32_t us = (uint32_t)std::llround(60000000.0 / bpm);
        vlq(t, 0); t.push_back(0xff); t.push_back(0x51); t.push_back(3); t.push_back((us >> 16) & 0xff); t.push_back((us >> 8) & 0xff); t.push_back(us & 0xff);
        int den = std::max(1, s.tsDen), pw = 0; while ((1 << pw) < den && pw < 6) pw++;
        vlq(t, 0); t.push_back(0xff); t.push_back(0x58); t.push_back(4); t.push_back((uint8_t)s.tsNum); t.push_back((uint8_t)pw); t.push_back(24); t.push_back(8);
        vlq(t, 0); t.push_back(0xff); t.push_back(0x2f); t.push_back(0); chunk(f, t);
    }
    for (size_t ti = 0; ti < s.tracks.size(); ti++) {
        struct Ev { long long tick; int order; uint8_t st, a, b; };   // order: 0 note-off перед note-on в тот же тик
        std::vector<Ev> ev; const int ch = s.tracks[ti].channel & 15; long long endTick = 0;
        for (const Note& n : s.notes) {
            if (n.track != (int)ti || n.len <= 0) continue;
            long long a = std::llround(std::max(0.0, n.start) * PPQ), b = std::llround((std::max(0.0, n.start) + n.len) * PPQ); if (b <= a) b = a + 1;
            int p = std::max(0, std::min(127, n.pitch)), v = std::max(1, std::min(127, n.vel));
            ev.push_back({a, 1, (uint8_t)(0x90 | ch), (uint8_t)p, (uint8_t)v}); ev.push_back({b, 0, (uint8_t)(0x80 | ch), (uint8_t)p, 0}); endTick = std::max(endTick, b);
        }
        std::stable_sort(ev.begin(), ev.end(), [](const Ev& x, const Ev& y) { return x.tick != y.tick ? x.tick < y.tick : x.order < y.order; });
        std::vector<uint8_t> t; metaText(t, 0, 0x03, s.tracks[ti].name); long long cur = 0;
        for (const Ev& e : ev) { vlq(t, (uint32_t)(e.tick - cur)); cur = e.tick; t.push_back(e.st); t.push_back(e.a); t.push_back(e.b); }
        vlq(t, 0); t.push_back(0xff); t.push_back(0x2f); t.push_back(0); chunk(f, t);
    }
    return f;
}

// ---- разбор (для проверки и импорта): возвращает false при неверном формате
inline bool parse(const std::vector<uint8_t>& d, Song& out) {
    size_t p = 0; auto r32 = [&](uint32_t& v) { if (p + 4 > d.size()) return false; v = (d[p] << 24) | (d[p + 1] << 16) | (d[p + 2] << 8) | d[p + 3]; p += 4; return true; };
    if (d.size() < 14 || d[0] != 'M' || d[1] != 'T' || d[2] != 'h' || d[3] != 'd') return false;
    p = 4; uint32_t len; r32(len);
    int fmt = (d[8] << 8) | d[9], ntr = (d[10] << 8) | d[11], ppq = (d[12] << 8) | d[13]; if (ppq <= 0 || (ppq & 0x8000)) return false; (void)fmt; p = 8 + len;
    out = Song(); out.tracks.clear(); out.notes.clear();
    for (int ti = 0; ti < ntr; ti++) {
        if (p + 8 > d.size() || d[p] != 'M' || d[p + 1] != 'T' || d[p + 2] != 'r' || d[p + 3] != 'k') return false; p += 4; uint32_t tl; if (!r32(tl) || p + tl > d.size()) return false;
        size_t e = p + tl; long long tick = 0; uint8_t run = 0; Track tr; int tIdx = ti - 1; struct Open { int pitch, ch; long long t; int vel; }; std::vector<Open> open; bool named = false;
        while (p < e) {
            uint32_t dt = 0; for (int k = 0; k < 4; k++) { uint8_t b = d[p++]; dt = (dt << 7) | (b & 0x7f); if (!(b & 0x80)) break; } tick += dt;
            uint8_t st = d[p]; if (st < 0x80) st = run; else p++;
            if (st == 0xff) {
                uint8_t ty = d[p++]; uint32_t ml = 0; for (int k = 0; k < 4; k++) { uint8_t b = d[p++]; ml = (ml << 7) | (b & 0x7f); if (!(b & 0x80)) break; }
                if (ty == 0x03 && !named) { std::string s((const char*)&d[p], ml); named = true; if (ti == 0) out.title = s; else tr.name = s; }
                else if (ty == 0x51 && ml == 3) { uint32_t us = (d[p] << 16) | (d[p + 1] << 8) | d[p + 2]; out.bpm = 60000000.0 / us; }
                else if (ty == 0x58 && ml >= 2) { out.tsNum = d[p]; out.tsDen = 1 << d[p + 1]; }
                p += ml; if (ty == 0x2f) break;
            } else if (st == 0xf0 || st == 0xf7) { uint32_t ml = 0; for (int k = 0; k < 4; k++) { uint8_t b = d[p++]; ml = (ml << 7) | (b & 0x7f); if (!(b & 0x80)) break; } p += ml; }
            else {
                run = st; int hi = st & 0xf0, ch = st & 15; int a = d[p++], b = 0; if (hi != 0xc0 && hi != 0xd0) b = d[p++];
                if (hi == 0x90 && b > 0) { open.push_back({a, ch, tick, b}); tr.channel = ch; }
                else if (hi == 0x80 || (hi == 0x90 && b == 0)) for (size_t k = 0; k < open.size(); k++) if (open[k].pitch == a && open[k].ch == ch) {
                    out.notes.push_back({tIdx, (double)open[k].t / ppq, (double)(tick - open[k].t) / ppq, a, open[k].vel}); open.erase(open.begin() + k); break; }
            }
        }
        p = e; if (ti > 0) out.tracks.push_back(tr);
    }
    return true;
}

/** Размещает клип-цикл (ноты в долях, длина цикла loopLen) на отрезке [at, at+span) - зацикливание как в Session/Arrangement. */
inline void placeLooped(std::vector<Note>& dst, int track, const float* notes4, int n, double loopLen, double at, double span, double srcOffset = 0) {
    if (loopLen <= 0 || span <= 0) return;
    for (int k = 0; k * loopLen < span + srcOffset; k++)
        for (int i = 0; i < n; i++) {
            double s = k * loopLen + notes4[i * 4] - srcOffset; if (s < 0 || s >= span || notes4[i * 4] >= loopLen) continue;
            double l = std::min((double)notes4[i * 4 + 1], span - s); if (l <= 0) continue;
            dst.push_back({track, at + s, l, (int)notes4[i * 4 + 2], (int)notes4[i * 4 + 3]});
        }
}
}   // namespace smf
