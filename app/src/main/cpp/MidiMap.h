// MidiMap.h - разбор входящих MIDI-сообщений и таблица MIDI Learn (CC -> ID параметра из Params.h).
// Потокобезопасно без блокировок: таблица - массив std::atomic, MIDI приходит из потока MidiReceiver, не из аудио-потока.
#pragma once
#include <atomic>
#include <cstdint>

namespace mmap {
constexpr int ANY_CH = 16;                       // привязка к любому каналу
enum Kind { None = 0, NoteOn, NoteOff, Param, Learned, AllOff };
struct Out { Kind kind = None; int ch = 0, a = 0, b = 0; uint32_t id = 0; float norm = 0.f; };   // NoteOn/Off: a = высота, b = velocity; Param/Learned: a = cc

class Mapper {
    std::atomic<uint32_t> map_[17][128];
    std::atomic<uint32_t> learn_{0};
public:
    Mapper() { clear(); }
    void clear() { for (auto& r : map_) for (auto& c : r) c.store(0, std::memory_order_relaxed); learn_.store(0); }
    void learn(uint32_t id) { learn_.store(id); }
    void cancelLearn() { learn_.store(0); }
    uint32_t learning() const { return learn_.load(); }
    /** Один параметр - один контроллер, один контроллер - один параметр. */
    void bind(int ch, int cc, uint32_t id) {
        if (ch < 0 || ch > ANY_CH || cc < 0 || cc > 127 || id == 0) return;
        unbindId(id); map_[ch][cc].store(id);
    }
    void unbind(int ch, int cc) { if (ch >= 0 && ch <= ANY_CH && cc >= 0 && cc < 128) map_[ch][cc].store(0); }
    void unbindId(uint32_t id) { for (auto& r : map_) for (auto& c : r) if (c.load() == id) c.store(0); }
    uint32_t lookup(int ch, int cc) const { uint32_t v = map_[ch & 15][cc & 127].load(); return v ? v : map_[ANY_CH][cc & 127].load(); }
    /** Записывает привязки тройками (ch, cc, id), возвращает их число. */
    int list(int32_t* out, int cap) const {
        int n = 0;
        for (int ch = 0; ch <= ANY_CH; ch++) for (int cc = 0; cc < 128; cc++) { uint32_t v = map_[ch][cc].load(); if (v && (n + 1) * 3 <= cap) { out[n * 3] = ch; out[n * 3 + 1] = cc; out[n * 3 + 2] = (int32_t)v; n++; } }
        return n;
    }
    Out handle(uint8_t status, uint8_t d1, uint8_t d2) {
        Out o; if (status < 0x80 || status >= 0xf0) return o;
        int hi = status & 0xf0; o.ch = status & 15; d1 &= 0x7f; d2 &= 0x7f;
        if (hi == 0x90 && d2 > 0) { o.kind = NoteOn; o.a = d1; o.b = d2; }
        else if (hi == 0x80 || hi == 0x90) { o.kind = NoteOff; o.a = d1; o.b = 0; }
        else if (hi == 0xb0) {
            if (d1 == 123 || d1 == 120) { o.kind = AllOff; return o; }
            if (d1 >= 120) return o;
            uint32_t want = learn_.load();
            if (want && learn_.compare_exchange_strong(want, 0)) { bind(o.ch, d1, want); o.kind = Learned; o.a = d1; o.id = want; o.norm = d2 / 127.f; return o; }
            uint32_t id = lookup(o.ch, d1); if (id) { o.kind = Param; o.a = d1; o.id = id; o.norm = d2 / 127.f; }
        }
        return o;
    }
};
}   // namespace mmap
