#include "MidiFile.h"
#include <cstdio>
static int fails = 0;
#define CK(c, m) do { if (!(c)) { printf("FAIL %s\n", m); fails++; } } while (0)
int main() {
    smf::Song s; s.bpm = 133.5; s.tsNum = 3; s.tsDen = 8; s.title = "Rest of";
    s.tracks = {{"Bass", 0}, {"Drums", 9}, {"Empty", 2}};
    s.notes = {{0, 0, 1, 36, 100}, {0, 1, 0.5, 40, 90}, {0, 1.5, 0.25, 43, 127}, {1, 0, 0.25, 36, 110}, {1, 0.5, 0.25, 38, 80}, {0, 70000.0 / 480, 1, 60, 64}};   // длинная дельта (VLQ >2 байт)
    auto f = smf::build(s); smf::Song r; CK(smf::parse(f, r), "parse ok");
    CK(f.size() > 14 && f[0] == 'M' && f[9] == 1 && f[11] == 4 && ((f[12] << 8) | f[13]) == 480, "header type1, 4 chunks, 480 ppq");
    CK(std::fabs(r.bpm - 133.5) < 0.01, "tempo"); CK(r.tsNum == 3 && r.tsDen == 8, "time signature"); CK(r.title == "Rest of", "title");
    CK(r.tracks.size() == 3 && r.tracks[0].name == "Bass" && r.tracks[1].name == "Drums" && r.tracks[2].name == "Empty", "track names");
    CK(r.tracks[1].channel == 9, "drum channel 10");
    CK(r.notes.size() == s.notes.size(), "note count");
    auto cnt = [&](int t) { int c = 0; for (auto& n : r.notes) if (n.track == t) c++; return c; };
    CK(cnt(0) == 4 && cnt(1) == 2 && cnt(2) == 0, "notes per track");
    bool ok = true; for (auto& a : s.notes) { bool found = false; for (auto& b : r.notes) if (b.track == a.track && b.pitch == a.pitch && b.vel == a.vel && std::fabs(b.start - a.start) < 1e-3 && std::fabs(b.len - a.len) < 1e-3) found = true; if (!found) ok = false; }
    CK(ok, "every note round-trips (start, len, pitch, velocity)");
    // note-off и note-on в один тик: off идёт первым (повтор одной высоты без залипания)
    { smf::Song q; q.tracks = {{"x", 0}}; q.notes = {{0, 0, 1, 60, 100}, {0, 1, 1, 60, 100}}; auto g = smf::build(q); smf::Song w; CK(smf::parse(g, w) && w.notes.size() == 2 && std::fabs(w.notes[0].len - 1) < 1e-3, "back-to-back same pitch"); }
    // зацикливание
    { std::vector<smf::Note> v; float n4[8] = {0, 1, 60, 100, 3, 2, 62, 90}; smf::placeLooped(v, 0, n4, 2, 4.0, 8.0, 8.5);   // цикл 4 доли на 8.5 долей: 3 прохода, последняя нота обрезана
      CK(v.size() == 5, "looped note count"); bool a = false, b = false; for (auto& x : v) { if (std::fabs(x.start - 11) < 1e-6 && std::fabs(x.len - 2) < 1e-6) a = true; if (std::fabs(x.start - 16) < 1e-6 && std::fabs(x.len - 0.5) < 1e-6) b = true; } CK(a && b, "tail notes clipped to span"); }
    // мусор
    { std::vector<uint8_t> bad = {1, 2, 3}; smf::Song w; CK(!smf::parse(bad, w), "reject garbage"); }
    printf(fails ? "FAILED\n" : "ALL OK\n"); return fails;
}
