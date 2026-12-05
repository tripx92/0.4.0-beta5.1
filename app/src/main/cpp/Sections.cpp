// Sections.cpp - Tree Arrangement: нелинейное дерево секций. Выполняется в аудио-потоке (без аллокаций; дерево приходит готовым указателем).
// Модель: секция = узел дерева со своими размещёнными клипами (позиции относительно начала секции) и длиной. Активная секция зациклена.
//  Launch  - немедленно начать секцию с фазы 0.
//  Queue   - сменить секцию в конце текущей фразы; если у текущей есть дочерний узел SF_FILL, он играет перед сменой (сбивка).
//  Branch  - перейти на параллельную ветку/вариант на ближайшем такте с сохранением фазы.
//  Fill    - узел SF_FILL / SF_ONESHOT: перекрывает основную партию до конца своей длины (при удержании - циклично), затем основная ветка
//            возвращается в ту фазу, где она была бы, если бы не прерывалась.
#include "Engine.h"
#include <cmath>

namespace mdaw {

static inline double phaseOf(const SecNode& n, double start, double b) {
    double len = std::max(0.25f, n.len); double p = std::fmod(b - start, len); return p < 0 ? p + len : p;
}

bool Engine::setSections(const float* d, int count) {
    SecTree* t = new SecTree();
    count = std::min(count, SEC_MAX_NODES);
    for (int i = 0; i < count; i++) {
        const float* r = d + (size_t)i * SEC_ROW; SecNode& n = t->node[i];
        n.used = r[0] > 0.5f; if (!n.used) continue;
        n.parent = (int)r[1]; n.variantOf = (int)r[2]; n.flags = (uint8_t)(int)r[3]; n.tempoScale = std::max(0.25f, std::min(4.f, r[4])); n.len = std::max(0.25f, r[5]);
        if (n.parent < 0 || n.parent >= SEC_MAX_NODES || n.parent == i) n.parent = -1;
        if (n.variantOf < 0 || n.variantOf >= SEC_MAX_NODES || n.variantOf == i) n.variantOf = -1;
        n.repeats = (uint8_t)std::max(0, std::min(64, (int)r[7])); n.nextChance = std::max(0.f, std::min(1.f, r[8]));
        n.nMacro = std::max(0, std::min(4, (int)r[9]));
        for (int k = 0; k < n.nMacro; k++) { const float* q = r + 10 + k * 4; n.macro[k] = SecMacro{(int)q[0], (int)q[1], q[2], std::max(0.f, q[3])}; if (n.macro[k].track < 0 || n.macro[k].track >= MAX_TRACKS) n.macro[k].track = -1; }
        int np = std::min((int)r[6], SEC_MAX_PLACE);
        for (int k = 0; k < np; k++) {
            const float* q = r + 26 + k * 4; ArrPlace p{(int)q[0], (int)q[1], q[2], q[3]};
            if (p.track < 0 || p.track >= MAX_TRACKS || p.scene < 0 || p.scene >= MAX_SCENES || p.len <= 0.f || p.start < 0.f) continue;
            n.pl[n.nPlace++] = p;
        }
    }
    cmd(OP_SEC_PUT, 0, 0, 0, 0, 0, t);
    return true;
}

void Engine::secSyncTracks(int node, double phase, double b0, bool onlyCovered) {
    (void)b0; const SecNode& N = sec->node[node];
    for (int t = 0; t < MAX_TRACKS; t++) {
        if (!trk[t].exists || trk[t].type == TT_GROUP) continue;
        if (onlyCovered) { bool any = false; for (int i = 0; i < N.nPlace; i++) if (N.pl[i].track == t) any = true; if (!any) continue; }
        int best = -1;
        for (int i = 0; i < N.nPlace; i++) { const ArrPlace& p = N.pl[i]; if (p.track != t || clips[t][p.scene].type == 0) continue;
            if (phase >= p.start - 1e-9 && phase < p.start + p.len - 1e-9 && (best < 0 || p.start >= N.pl[best].start)) best = i; }
        if (best >= 0) {
            const ArrPlace& p = N.pl[best]; double cl = std::max(0.25f, clips[t][p.scene].lenBeats);
            startClip(t, p.scene, LG_OFF); rt[t].clipBeat = std::fmod(phase - p.start, cl); rt[t].fadeIn = rt[t].clipBeat > 0 ? 1.f : 0.f;
        } else if (rt[t].playing >= 0) stopNow(t);
    }
}

void Engine::secApplyParam(int t, int p, float v) {
    if (t < 0 || t >= MAX_TRACKS || !trk[t].exists) return; Track& T = trk[t];
    switch (p) { case 0: T.vol = std::max(0.f, std::min(1.f, v)); break; case 2: T.sendA = std::max(0.f, std::min(1.f, v)); break; case 3: T.sendB = std::max(0.f, std::min(1.f, v)); break;
        case 10: T.stripCut = std::max(0.f, std::min(1.f, v)); break; case 11: T.stripRes = std::max(0.f, std::min(1.f, v)); break; case 12: T.stripDrive = std::max(0.f, std::min(1.f, v)); break; }
}
void Engine::secGlideStep(double b) {
    for (SecGlide& g : secGlide) { if (!g.on) continue; double k = g.dur <= 1e-6 ? 1.0 : (b - g.start) / g.dur; if (k >= 1.0) { secApplyParam(g.t, g.p, g.to); g.on = false; } else if (k > 0.0) secApplyParam(g.t, g.p, g.from + (g.to - g.from) * (float)k); }
}
void Engine::secEnter(int node, double at, double phase, double b0) {
    secCur = node; secStart = at - phase; secLoops = 0; const SecNode& N = sec->node[node];
    for (SecGlide& g : secGlide) g.on = false;
    for (int i = 0; i < N.nMacro && i < 8; i++) {
        const SecMacro& m = N.macro[i]; if (m.track < 0 || !trk[m.track].exists) continue; Track& T = trk[m.track];
        float cur = m.param == 0 ? T.vol : m.param == 2 ? T.sendA : m.param == 3 ? T.sendB : m.param == 10 ? T.stripCut : m.param == 11 ? T.stripRes : T.stripDrive;
        if (m.param >= 10 && T.stripType == 0) T.stripType = 1;      // фильтр-макро включает ФНЧ канала
        SecGlide& g = secGlide[i]; g.on = true; g.t = m.track; g.p = m.param; g.from = cur; g.to = m.value; g.start = at; g.dur = m.glideBeats;
    }
    bpm = std::max(20.0, std::min(300.0, secBaseBpm * N.tempoScale));
    secSyncTracks(node, phase, b0);
}

double Engine::secPhase(int node, double b) const { return phaseOf(sec->node[node], secStart, b); }

void Engine::secCommand(const Cmd& c) {
    auto ok = [&](int n) { return sec && n >= 0 && n < SEC_MAX_NODES && sec->node[n].used; };
    switch (c.op) {
        case OP_SEC_PUT: {
            SecTree* o = sec; sec = (SecTree*)c.ptr; retire(8, o);
            if (secCur >= 0 && !ok(secCur)) secCur = -1;
            secOv = secOvQueued = secPend = -1; secPendKind = 0; break; }
        case OP_SEC_ON:
            secOn = c.a != 0; if (c.b > 0) secRng = (uint32_t)c.b * 2654435761u | 1u;
            if (secOn) { arrOn = false; secBaseBpm = bpm / ((secCur >= 0 && ok(secCur)) ? sec->node[secCur].tempoScale : 1.f); secPrev = -1.0; }
            break;
        case OP_SEC_LAUNCH: case OP_SEC_QUEUE: case OP_SEC_BRANCH: {
            if (!ok(c.a)) break;
            if (!playing) { playing = true; lastQ = -1; lastBi = -1; }
            const SecNode& N = sec->node[c.a];
            if (c.op == OP_SEC_LAUNCH && (N.flags & (SF_FILL | SF_ONESHOT))) { secOvQueued = c.a; secOvQueuedHeld = false; break; }
            if (c.op == OP_SEC_LAUNCH || secCur < 0) { secPend = c.a; secPendKind = 3; secOv = -1; secOvQueued = -1; }
            else { secPend = c.a; secPendKind = c.op == OP_SEC_QUEUE ? 1 : 2; secPendFill = false; }
            break; }
        case OP_SEC_FILL: {
            if (!ok(c.a)) break;
            if (!playing) { playing = true; lastQ = -1; lastBi = -1; }
            if (c.b) { if (secOv == c.a) secOvHeld = true; else { secOvQueued = c.a; secOvQueuedHeld = true; } }
            else { if (secOv == c.a) secOvHeld = false; if (secOvQueued == c.a) secOvQueuedHeld = false; }
            break; }
        case OP_SEC_STOP:
            secCur = -1; secOv = secOvQueued = secPend = -1; secPendKind = 0;
            for (int t = 0; t < MAX_TRACKS; t++) if (trk[t].exists && rt[t].playing >= 0) stopNow(t);
            break;
    }
}

void Engine::sectionStep(double b0, double b1) {
    const double EPS = 1e-6;
    bool jumped = secPrev < 0.0 || std::fabs(b0 - secPrev) > 1e-6;
    secPrev = b1;
    auto publish = [&]() {
        secState[0].store((float)secCur); secState[1].store((float)secOv); secState[2].store((float)(secPendKind == 0 ? secOvQueued : secPend));
        double ph = 0; if (secOv >= 0) ph = phaseOf(sec->node[secOv], secOvStart, b0); else if (secCur >= 0) ph = phaseOf(sec->node[secCur], secStart, b0);
        secState[3].store((float)ph);
    };
    auto ok = [&](int n) { return n >= 0 && n < SEC_MAX_NODES && sec->node[n].used; };
    auto placeEvents = [&](const SecNode& N, double start, const SecNode* mask) {
        double len = std::max(0.25f, N.len);
        for (int i = 0; i < N.nPlace; i++) {
            const ArrPlace& p = N.pl[i]; int t = p.track; if (!trk[t].exists || clips[t][p.scene].type == 0) continue;
            if (mask) { bool cov = false; for (int k = 0; k < mask->nPlace; k++) if (mask->pl[k].track == t) cov = true; if (cov) continue; }
            double kk = std::ceil((b0 - start - p.start) / len - EPS); if (kk < 0) kk = 0; double s = start + kk * len + p.start;
            if (s >= b0 - EPS && s < b1 - EPS) { startClip(t, p.scene, LG_OFF); continue; }
            double k2 = std::ceil((b0 - start - p.start - p.len) / len - EPS); if (k2 < 0) k2 = 0; double e = start + k2 * len + p.start + p.len;
            if (e > b0 + EPS && e <= b1 + EPS && rt[t].playing == p.scene) {
                bool next = false; double rel = std::fmod(e - start, len);
                for (int k = 0; k < N.nPlace; k++) if (N.pl[k].track == t) { double d = std::fabs(std::fmod(N.pl[k].start - rel + len * 4, len)); if (d < 1e-4 || len - d < 1e-4) next = true; }
                if (!next) stopNow(t);
            }
        }
    };
    if (jumped) { secOv = secOvQueued = -1; if (secCur >= 0 && ok(secCur)) { secEnter(secCur, b0, 0.0, b0); publish(); return; } else secCur = -1; }
    secGlideStep(b0);
    // --- немедленный запуск
    if (secPendKind == 3) { int n = secPend; secPend = -1; secPendKind = 0; if (ok(n)) { secOv = -1; secEnter(n, b0, 0.0, b0); publish(); return; } }
    // --- старт перекрытия (fill / one-shot) на ближайшей доле
    if (secOvQueued >= 0) {
        double nb = std::ceil(b0 - EPS);
        if (nb < b1 - EPS) {
            int n = secOvQueued; secOvQueued = -1;
            if (ok(n) && secOv < 0) {
                int ret = secCur >= 0 ? secCur : sec->node[n].parent; double rp = secCur >= 0 ? phaseOf(sec->node[secCur], secStart, nb) : 0.0;
                secOv = n; secOvStart = nb; secOvRet = ok(ret) ? ret : -1; secOvRetPhase = rp; secOvTarget = -1; secOvHeld = secOvQueuedHeld;
                secSyncTracks(n, 0.0, nb, true); publish(); return;
            }
        }
    }
    // --- активное перекрытие
    if (secOv >= 0) {
        const SecNode& O = sec->node[secOv]; double len = std::max(0.25f, O.len);
        double k = std::ceil((b0 - secOvStart) / len - EPS); if (k < 1) k = 1; double w = secOvStart + k * len;
        if (w >= b0 - EPS && w < b1 - EPS && !secOvHeld) {
            int target = secOvTarget, ret = secOvRet; double rp = secOvRetPhase, os = secOvStart; secOv = -1; secOvTarget = -1;
            if (ok(target)) { const SecNode& T = sec->node[target]; if (T.flags & (SF_FILL | SF_ONESHOT)) { secOvQueued = target; secOvQueuedHeld = false; } else secEnter(target, w, 0.0, b0); }
            else if (ok(ret)) { double rl = std::max(0.25f, sec->node[ret].len); double ph = std::fmod(rp + (w - os), rl); secEnter(ret, w, ph, b0); }
            else { secCur = -1; for (int t = 0; t < MAX_TRACKS; t++) if (trk[t].exists && rt[t].playing >= 0) stopNow(t); }
            publish(); return;
        }
        placeEvents(O, secOvStart, nullptr);
        if (ok(secOvRet)) placeEvents(sec->node[secOvRet], secStart, &O);   // дорожки, не затронутые перекрытием, продолжают основную партию
        publish(); return;
    }
    if (secCur < 0 || !ok(secCur)) { secCur = -1; publish(); return; }
    const SecNode& C = sec->node[secCur]; double len = std::max(0.25f, C.len);
    // --- отложенные переходы
    if (secPendKind == 2 && ok(secPend)) {          // branch: на ближайшем такте, фаза сохраняется
        double nb = std::ceil(b0 / 4.0 - EPS) * 4.0;
        if (nb >= b0 - EPS && nb < b1 - EPS) {
            int n = secPend; secPend = -1; secPendKind = 0; double ph = std::fmod(phaseOf(C, secStart, nb), std::max(0.25f, sec->node[n].len));
            secEnter(n, nb, ph, b0); publish(); return; }
    } else if (secPendKind == 1 && ok(secPend)) {   // queue: в конце фразы, с fill перед сменой
        double k = std::ceil((b0 - secStart) / len - EPS); if (k < 1) k = 1; double w = secStart + k * len;
        int fill = -1;
        for (int i = 0; i < SEC_MAX_NODES && fill < 0; i++) { const SecNode& F = sec->node[i]; if (F.used && F.parent == secCur && (F.flags & SF_FILL) && F.len < len - EPS) fill = i; }
        if (fill >= 0 && !secPendFill) {
            double fa = w - sec->node[fill].len;
            if (fa >= b0 - EPS && fa < b1 - EPS) {
                secPendFill = true; secOv = fill; secOvStart = fa; secOvRet = secCur; secOvRetPhase = phaseOf(C, secStart, fa); secOvTarget = secPend; secOvHeld = false;
                secPend = -1; secPendKind = 0; secSyncTracks(fill, 0.0, fa, true); publish(); return;
            }
        }
        if (w >= b0 - EPS && w < b1 - EPS) {
            int n = secPend; secPend = -1; secPendKind = 0; secPendFill = false;
            if (sec->node[n].flags & (SF_FILL | SF_ONESHOT)) { secOvQueued = n; secOvQueuedHeld = false; } else { secEnter(n, w, 0.0, b0); publish(); return; }
        }
    }
    // --- авто-циклы и вероятностные переходы: после `repeats` проходов с вероятностью nextChance идём в случайного ребёнка (у листа - возвращаемся к родителю)
    if (C.repeats > 0 && secPendKind == 0) {
        double k = std::ceil((b0 - secStart) / len - EPS); if (k < 1) k = 1; double w = secStart + k * len;
        if (w >= b0 - EPS && w < b1 - EPS) {
            if (++secLoops >= C.repeats) {
                secLoops = 0;
                if (secRand() < C.nextChance) {
                    int cand[SEC_MAX_NODES], nc = 0; for (int i = 0; i < SEC_MAX_NODES; i++) { const SecNode& X = sec->node[i]; if (X.used && X.parent == secCur && !(X.flags & (SF_FILL | SF_ONESHOT))) cand[nc++] = i; }
                    int target = nc > 0 ? cand[std::min(nc - 1, (int)(secRand() * nc))] : (ok(C.parent) ? C.parent : -1);
                    if (target >= 0) { secEnter(target, w, 0.0, b0); publish(); return; }
                }
            }
        }
    }
    placeEvents(C, secStart, nullptr);
    publish();
}

}  // namespace mdaw
