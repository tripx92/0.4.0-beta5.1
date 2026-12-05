#include "Engine.h"
#include <cstdio>
#include <cmath>
#include <vector>
#include <array>
using namespace mdaw;
static int fails = 0;
#define CK(c, m) do { if (!(c)) { printf("FAIL %s\n", m); fails++; } } while (0)
static void put(std::vector<float>& d, int node, int parent, int var, int flags, float len, int reps, float chance, std::vector<std::array<float,4>> pl, std::vector<std::array<float,4>> mac = {}) {
    if ((int)d.size() < (node + 1) * SEC_ROW) d.resize((node + 1) * SEC_ROW, 0.f);
    float* r = &d[node * SEC_ROW]; r[0] = 1; r[1] = parent; r[2] = var; r[3] = flags; r[4] = 1.f; r[5] = len; r[6] = pl.size(); r[7] = reps; r[8] = chance; r[9] = mac.size();
    for (size_t i = 0; i < mac.size(); i++) for (int k = 0; k < 4; k++) r[10 + i * 4 + k] = mac[i][k];
    for (size_t i = 0; i < pl.size(); i++) for (int k = 0; k < 4; k++) r[26 + i * 4 + k] = pl[i][k];
}
static void run(Engine& e, double beats, double bpm = 120) { std::vector<float> b(2 * 1024); long long fr = (long long)(beats * 60.0 / bpm * 48000); while (fr > 0) { int n = (int)std::min<long long>(1024, fr); e.renderBlock(b.data(), n); fr -= n; } }
static std::vector<int> walk(int seed, float chance, int reps, int steps) {
    auto ep = std::make_unique<Engine>(); Engine& e = *ep; e.buildDemo(); e.drainRetired(); e.cmd(OP_BPM, 0, 0, 0, 120.f, 0);
    std::vector<float> d;
    put(d, 0, -1, -1, 0, 4, reps, chance, {{0, 2, 0, 4}});
    put(d, 1, 0, -1, 0, 4, reps, chance, {{0, 4, 0, 4}});
    put(d, 2, 0, -1, 0, 4, reps, chance, {{0, 5, 0, 4}});
    e.setSections(d.data(), 3); e.cmd(OP_SEC_ON, 1, seed, 0, 0, 0); e.cmd(OP_SEC_LAUNCH, 0, 0, 0, 0, 0);
    std::vector<int> seq; float st[4]; run(e, 0.1);
    for (int i = 0; i < steps; i++) { e.getSectionState(st); seq.push_back((int)st[0]); run(e, 4.0); }
    return seq;
}
int main() {
    // chance 1, repeats 1: A -> child -> A -> child ...
    { auto s = walk(7, 1.f, 1, 8); bool ok = true; for (int i = 0; i < 8; i++) if ((i % 2 == 0) != (s[i] == 0)) ok = false; CK(ok, "chance=1 alternates parent/child"); }
    // chance 0: stays
    { auto s = walk(7, 0.f, 1, 8); bool ok = true; for (int v : s) if (v != 0) ok = false; CK(ok, "chance=0 stays in A"); }
    // repeats=2: each section plays 2 passes (8 beats = 2 samples)
    { auto s = walk(7, 1.f, 2, 8); CK(s[0] == 0 && s[1] == 0 && s[2] != 0 && s[3] != 0 && s[4] == 0, "repeats=2 holds two passes"); }
    // determinism
    { auto a = walk(42, 0.5f, 1, 24), b = walk(42, 0.5f, 1, 24), c = walk(43, 0.5f, 1, 24), c2 = walk(99, 0.5f, 1, 24); CK(a == b, "same seed same sequence"); CK(a != c || a != c2, "different seed differs"); }
    // statistics at 0.5 from root: over 200 passes leaves ~ half the time
    { auto s = walk(5, 0.5f, 1, 200); int stay = 0; for (size_t i = 1; i < s.size(); i++) if (s[i] == s[i - 1]) stay++; CK(stay > 40 && stay < 160, "chance 0.5 is neither always nor never"); }
    // macro glide: sendA of track 0 -> 0.8 over 4 beats upon entering B
    { auto ep = std::make_unique<Engine>(); Engine& e = *ep; e.buildDemo(); e.drainRetired(); e.cmd(OP_BPM, 0, 0, 0, 120.f, 0);
      std::vector<float> d; put(d, 0, -1, -1, 0, 8, 0, 0, {{0, 2, 0, 8}}); put(d, 1, -1, 0, 0, 8, 0, 0, {{0, 4, 0, 8}}, {{0, 2, 0.8f, 4}});
      e.setSections(d.data(), 2); e.cmd(OP_SEC_ON, 1, 1, 0, 0, 0); e.cmd(OP_TRK_SET, 0, 2, 0, 0.f, 0); e.cmd(OP_SEC_LAUNCH, 0, 0, 0, 0, 0); run(e, 1);
      float cfg[176]; e.getTrackCfg(0, cfg); float a0 = cfg[5];
      e.cmd(OP_SEC_LAUNCH, 1, 0, 0, 0, 0); run(e, 2.0); e.getTrackCfg(0, cfg); float mid = cfg[5];
      run(e, 3.0); e.getTrackCfg(0, cfg); float end = cfg[5];
      printf("a0=%.3f mid=%.3f end=%.3f\n", a0, mid, end);
      CK(std::fabs(a0 - 0.f) < 0.01f, "start 0"); CK(mid > 0.3f && mid < 0.5f, "midway ~0.4"); CK(std::fabs(end - 0.8f) < 0.01f, "end 0.8"); }
    printf(fails ? "FAILED\n" : "ALL OK\n"); return fails;
}
