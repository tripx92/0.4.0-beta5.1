#include "Engine.h"
#include <cstdio>
#include <cmath>
#include <vector>
using namespace mdaw;
static int fails = 0;
#define CK(c, m) do { if (!(c)) { printf("FAIL %s\n", m); fails++; } } while (0)
struct Ev { int t, s; float b; };
static std::vector<Ev> drain(Engine& e) { float ev[300]; std::vector<Ev> v; int n; while ((n = e.pollArrEvents(ev, 100)) > 0) for (int i = 0; i < n; i++) v.push_back({(int)ev[i*3], (int)ev[i*3+1], ev[i*3+2]}); return v; }
static bool has(const std::vector<Ev>& v, int t, int s, float b0, float b1) { for (auto& x : v) if (x.t == t && x.s == s && x.b >= b0 && x.b <= b1) return true; return false; }
static void put(std::vector<float>& d, int node, int parent, int var, int flags, float scale, float len, std::vector<std::array<float,4>> pl) {
    if ((int)d.size() < (node + 1) * SEC_ROW) d.resize((node + 1) * SEC_ROW, 0.f);
    float* r = &d[node * SEC_ROW]; r[0] = 1; r[1] = parent; r[2] = var; r[3] = flags; r[4] = scale; r[5] = len; r[6] = pl.size();
    for (size_t i = 0; i < pl.size(); i++) for (int k = 0; k < 4; k++) r[7 + i * 4 + k] = pl[i][k];
}
static void run(Engine& e, double beats, double bpm = 120) { std::vector<float> b(2 * 1024); long long fr = (long long)(beats * 60.0 / bpm * 48000); while (fr > 0) { int n = (int)std::min<long long>(1024, fr); e.renderBlock(b.data(), n); fr -= n; } }
int main() {
    auto ep = std::make_unique<Engine>(); Engine& e = *ep; e.buildDemo(); e.drainRetired();
    e.cmd(OP_BPM, 0, 0, 0, 120.f, 0);
    std::vector<float> d;
    put(d, 0, -1, -1, 0, 1.f, 16, {{0, 2, 0, 16}, {1, 2, 0, 16}});            // A
    put(d, 1, -1, 0, 0, 1.f, 16, {{0, 4, 0, 16}, {1, 4, 0, 16}});             // B (вариант A)
    put(d, 2, 0, -1, SF_FILL, 1.f, 2, {{0, 1, 0, 2}});                         // fill A: только дорожка 0
    put(d, 3, 0, -1, SF_ONESHOT, 1.f, 4, {{2, 3, 0, 4}});                      // one-shot A на дорожке 2
    e.setSections(d.data(), 4); e.cmd(OP_SEC_ON, 1, 0, 0, 0, 0); e.cmd(OP_ARR_REC, 1, 0, 0, 0, 0);
    e.cmd(OP_SEC_LAUNCH, 0, 0, 0, 0, 0); run(e, 3);
    auto v = drain(e); float st[4]; e.getSectionState(st);
    CK(has(v, 0, 2, 0, 0.1f) && has(v, 1, 2, 0, 0.1f), "A started at 0"); CK((int)st[0] == 0, "state cur=A"); CK(std::fabs(st[3] - 3.f) < 0.1f, "phase ~3");
    // Queue B: fill на 14, B на 16
    e.cmd(OP_SEC_QUEUE, 1, 0, 0, 0, 0); run(e, 10.5f); v = drain(e);
    CK(!has(v, 0, 1, 0, 20), "fill not yet"); run(e, 1.0f); v = drain(e); e.getSectionState(st);
    CK(has(v, 0, 1, 13.9f, 14.2f), "fill starts at 14"); CK(!has(v, 1, -5, 0, 40) && (int)st[1] == 2, "overlay state=fill");
    run(e, 2.0f); v = drain(e); e.getSectionState(st);
    CK(has(v, 0, 4, 15.9f, 16.2f) && has(v, 1, 4, 15.9f, 16.2f), "B entered at 16"); CK((int)st[0] == 1 && (int)st[1] == -1, "state cur=B");
    // Branch обратно на A на ближайшем такте (20), фаза сохраняется
    run(e, 0.5f); e.cmd(OP_SEC_BRANCH, 0, 0, 0, 0, 0); run(e, 4.0f); v = drain(e); e.getSectionState(st);
    CK(has(v, 0, 2, 19.9f, 20.2f), "branch at bar 20"); CK((int)st[0] == 0, "cur=A after branch"); CK(std::fabs(st[3] - 5.0f) < 0.3f, "phase kept (4 at bar 20, 5 at 21)");
    // Fill вручную (удержание): запуск, удерживаем 3 доли, отпускаем
    e.cmd(OP_SEC_FILL, 2, 1, 0, 0, 0); run(e, 1.5f); e.getSectionState(st); CK((int)st[1] == 2, "held fill active"); run(e, 4.0f); e.getSectionState(st); CK((int)st[1] == 2, "still held after >len");
    e.cmd(OP_SEC_FILL, 2, 0, 0, 0, 0); run(e, 2.1f); e.getSectionState(st); CK((int)st[1] == -1 && (int)st[0] == 0, "fill released, back to A"); drain(e);
    // One-shot: играет один раз и возвращается
    e.cmd(OP_SEC_LAUNCH, 3, 0, 0, 0, 0); run(e, 1.2f); v = drain(e); e.getSectionState(st); CK(has(v, 2, 3, 0, 1000) && (int)st[1] == 3, "oneshot started");
    run(e, 4.5f); e.getSectionState(st); CK((int)st[1] == -1 && (int)st[0] == 0, "oneshot ended, back to parent A");
    // Stop
    e.cmd(OP_SEC_STOP, 0, 0, 0, 0, 0); run(e, 0.2f); e.getSectionState(st); CK((int)st[0] == -1, "stopped");
    // tempo scale
    { auto fp = std::make_unique<Engine>(); Engine& f = *fp; f.buildDemo(); f.drainRetired(); f.cmd(OP_BPM, 0, 0, 0, 100.f, 0);
      std::vector<float> d2; put(d2, 0, -1, -1, 0, 1.f, 8, {{0, 2, 0, 8}}); put(d2, 1, -1, 0, 0, 1.5f, 8, {{0, 4, 0, 8}});
      f.setSections(d2.data(), 2); f.cmd(OP_SEC_ON, 1, 0, 0, 0, 0); f.cmd(OP_SEC_LAUNCH, 0, 0, 0, 0, 0); run(f, 1, 100); f.cmd(OP_SEC_LAUNCH, 1, 0, 0, 0, 0); run(f, 0.2f, 100);
      std::vector<float> s(SNAP_SIZE); f.snapshot(s.data()); CK(std::fabs(s[1] - 150.f) < 0.5f, "tempo scale 1.5 -> 150 bpm"); }
    // Нулевая нагрузка: без дерева шаг безопасен
    { auto gp = std::make_unique<Engine>(); Engine& g = *gp; g.buildDemo(); g.cmd(OP_SEC_ON, 1, 0, 0, 0, 0); g.cmd(OP_PLAY, 0, 0, 0, 0, 0); run(g, 2); g.cmd(OP_SEC_LAUNCH, 5, 0, 0, 0, 0); run(g, 1); }
    printf(fails ? "FAILED\n" : "ALL OK\n"); return fails;
}
