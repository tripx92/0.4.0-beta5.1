#include "MidiMap.h"
#include "Params.h"
#include "treedaw_api.h"
#include "Engine.h"
#include <cmath>
#include <cstdio>
#include <vector>
static int fails = 0;
#define CK(c, m) do { if (!(c)) { printf("FAIL %s\n", m); fails++; } } while (0)
int main() {
    mmap::Mapper m;
    auto n1 = m.handle(0x90, 60, 100); CK(n1.kind == mmap::NoteOn && n1.a == 60 && n1.b == 100 && n1.ch == 0, "note on");
    auto n2 = m.handle(0x93, 62, 0); CK(n2.kind == mmap::NoteOff && n2.a == 62 && n2.ch == 3, "note on vel0 = off");
    CK(m.handle(0x80, 64, 40).kind == mmap::NoteOff, "note off");
    CK(m.handle(0xb0, 7, 64).kind == mmap::None, "unmapped CC ignored");
    CK(m.handle(0xe0, 0, 64).kind == mmap::None && m.handle(0xf8, 0, 0).kind == mmap::None && m.handle(0x40, 1, 1).kind == mmap::None, "pitch bend / clock / garbage ignored");
    CK(m.handle(0xb0, 123, 0).kind == mmap::AllOff, "CC123 all notes off");
    uint32_t volId = tdaw_param_id(TDAW_SCOPE_TRACK, 2, 0), panId = tdaw_param_id(TDAW_SCOPE_TRACK, 2, 1);
    m.learn(volId); CK(m.learning() == volId, "armed");
    auto l = m.handle(0xb1, 21, 100); CK(l.kind == mmap::Learned && l.a == 21 && l.id == volId && l.ch == 1, "learned next CC");
    CK(m.learning() == 0, "learn auto-disarms");
    auto p = m.handle(0xb1, 21, 127); CK(p.kind == mmap::Param && p.id == volId && p.norm == 1.f, "mapped CC -> param");
    CK(m.handle(0xb2, 21, 127).kind == mmap::None, "other channel not mapped (exact channel)");
    CK(std::fabs(m.handle(0xb1, 21, 0).norm) < 1e-6f, "CC 0 -> 0");
    // перепривязка: тот же параметр на другой CC освобождает старый
    m.learn(volId); m.handle(0xb1, 22, 1); CK(m.handle(0xb1, 21, 5).kind == mmap::None && m.handle(0xb1, 22, 5).kind == mmap::Param, "one param, one controller");
    // тот же CC на другой параметр вытесняет прежний
    m.learn(panId); m.handle(0xb1, 22, 1); CK(m.handle(0xb1, 22, 64).id == panId, "one controller, one param");
    // любой канал
    m.bind(mmap::ANY_CH, 74, volId); CK(m.handle(0xb5, 74, 10).id == volId && m.handle(0xb9, 74, 10).id == volId, "any-channel binding");
    // список и очистка
    int32_t buf[30]; int n = m.list(buf, 30); bool found = false; for (int i = 0; i < n; i++) if (buf[i * 3] == 16 && buf[i * 3 + 1] == 74 && (uint32_t)buf[i * 3 + 2] == volId) found = true; CK(n == 2 && found, "list returns bindings");
    m.clear(); CK(m.list(buf, 30) == 0, "clear");
    // сохранение/восстановление: ту же таблицу собираем из списка
    m.bind(1, 21, volId); m.bind(0, 7, panId); int32_t sv[30]; int k = m.list(sv, 30); mmap::Mapper r; for (int i = 0; i < k; i++) r.bind(sv[i * 3], sv[i * 3 + 1], (uint32_t)sv[i * 3 + 2]);
    CK(r.lookup(1, 21) == volId && r.lookup(0, 7) == panId, "restore from list");
    // нормализованное значение реально попадает в диапазон параметра (реестр Params.h)
    { TdawEngine* e = tdaw_create(); tdaw_build_demo(e); std::vector<float> o(2 * 256); tdaw_process(e, o.data(), 256, nullptr, 0);
      float c0[176], c1[176]; mdaw::Engine* E = (mdaw::Engine*)e; E->getTrackCfg(0, c0); uint32_t id = tdaw_param_id(TDAW_SCOPE_TRACK, 0, 0);
      tdaw_param_set_norm(e, id, 0.25f); tdaw_process(e, o.data(), 256, nullptr, 0); E->getTrackCfg(0, c0); tdaw_param_set_norm(e, id, 1.0f); tdaw_process(e, o.data(), 256, nullptr, 0); E->getTrackCfg(0, c1);
      printf("vol norm .25 -> %.3f, 1.0 -> %.3f\n", c0[3], c1[3]); CK(c0[3] != c1[3] && c1[3] > c0[3], "CC value changes the engine parameter"); tdaw_destroy(e); }
    printf(fails ? "FAILED\n" : "ALL OK\n"); return fails;
}
