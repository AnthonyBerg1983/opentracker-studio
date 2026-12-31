// OpenTracker -- MIDI TX byte queue of one port (MidiPorts). Platform
// independent (host tests). Producers: MidiPorts::send() from any context, in
// a short IRQ-off section. Consumers: pump(), also with IRQs off, so the audio
// block end and the main loop can both drain the DIN port.
#pragma once

#include <stdint.h>
#include "hal_api.h"

namespace ot {
namespace hal {

struct MidiTxQueue {
    enum class PriorityMode : uint8_t {
        kBalanced = 0,
        kClockFirst = 1,
        kNotesAndMod = 2,
        kStrictFifo = 3,
    };

    static constexpr uint32_t kSize = 1024;   // power of two
    static constexpr uint32_t kHiSize = 256;
    static constexpr uint32_t kLoDescSize = 128;
    static constexpr uint32_t kHiDescSize = 64;
    static constexpr uint32_t kHiPriorityMaxStreak = 8;
    struct Descriptor {
        uint32_t start;
        uint32_t len;
        bool consumed;
    };
    uint8_t buf[kSize];
    volatile uint32_t head = 0, tail = 0;
    uint8_t hiBuf[kHiSize];
    volatile uint32_t hiHead = 0, hiTail = 0;
    Descriptor loDesc[kLoDescSize] = {};
    Descriptor hiDesc[kHiDescSize] = {};
    volatile uint32_t loDescHead = 0, loDescTail = 0;
    volatile uint32_t hiDescHead = 0, hiDescTail = 0;
    volatile uint8_t rtPendingCount = 0;
    bool active = false;
    bool activeHigh = false;
    uint32_t activePos = 0, activeRemaining = 0;
    uint32_t lastPumpedHi = 0, lastPumpedLo = 0;
    uint8_t lastKinds[64] = {};
    uint32_t lastKindCount = 0;
    uint8_t globalPriority = 0;
    uint32_t channelPriority = 0;
    uint32_t hiStreak = 0;
    uint32_t hiDropped = 0, loDropped = 0;
    uint32_t hiDroppedTotal = 0, loDroppedTotal = 0;
    uint32_t rtPreemptCount = 0;

    uint8_t modeForChannel(uint8_t ch) const {
        ch &= 0x0Fu;
        return uint8_t((channelPriority >> (ch * 2)) & 0x03u);
    }
    static uint8_t modeForChannel(uint32_t table, uint8_t ch) {
        ch &= 0x0Fu;
        return uint8_t((table >> (ch * 2)) & 0x03u);
    }
    uint8_t priorityModeForStatus(uint8_t status) const {
        if (status >= 0xF8) return globalPriority & 0x03u;
        if (status >= 0x80 && status < 0xF0)
            return modeForChannel(status & 0x0Fu);
        return uint8_t(PriorityMode::kStrictFifo);
    }
    bool isHighPriorityMsg(const uint8_t* d, uint32_t n) const {
        if (!d || n == 0) return false;
        const uint8_t status = d[0];
        if (status >= 0xF8)
            return (globalPriority & 0x03u) != uint8_t(PriorityMode::kStrictFifo);
        if (status >= 0xF0) return false;
        if (status < 0x80) return false;  // running status is not classified here

        const uint8_t type = status & 0xF0;
        const uint8_t mode = modeForChannel(status & 0x0Fu);
        if (mode == uint8_t(PriorityMode::kStrictFifo)) return false;
        if (mode == uint8_t(PriorityMode::kClockFirst)) return false;
        if (mode == uint8_t(PriorityMode::kNotesAndMod)) {
            if (type == 0x80 || type == 0x90 || type == 0xA0 ||
                type == 0xC0 || type == 0xD0 || type == 0xE0)
                return true;
            if (type == 0xB0 && n >= 2)
                return d[1] == 1 || d[1] == 64;
            return false;
        }
        // Balanced
        if (type == 0x80 || type == 0x90 || type == 0xA0 ||
            type == 0xC0 || type == 0xE0)
            return true;
        return false;
    }

    // MIDI clock (0xF8) latency, queued -> on the wire: the oldest unsent
    // clock byte's position and time, the window maximum and count.
    uint32_t clkPos = 0, clkAtUs = 0;
    bool clkPending = false;
    bool clkQueueHigh = false;
    uint32_t clkLateMaxUs = 0, clkCount = 0;

    uint32_t used() const { return head - tail; }
    uint32_t hiUsed() const { return hiHead - hiTail; }
    uint32_t loUsed() const { return used(); }
    void takeDropStats(uint32_t* hi, uint32_t* lo) {
        if (hi) { *hi = hiDropped; hiDropped = 0; }
        if (lo) { *lo = loDropped; loDropped = 0; }
    }
    uint32_t dropped() const { return hiDroppedTotal + loDroppedTotal; }

    static uint32_t messageLength(const uint8_t* d, uint32_t n) {
        if (!d || n == 0 || d[0] < 0x80) return 0;
        const uint8_t status = d[0];
        if (status >= 0xF8) return 1;
        if (status == 0xF0) return 0;
        if (status >= 0xF0) {
            const uint32_t len = status == 0xF2 ? 3 : (status == 0xF1 || status == 0xF3 ? 2 : 1);
            if (len > n) return 0;
            for (uint32_t i = 1; i < len; ++i)
                if (d[i] >= 0x80) return 0;
            return len;
        }
        const uint32_t len = (status & 0xE0) == 0xC0 ? 2 : 3;
        if (len > n) return 0;
        for (uint32_t i = 1; i < len; ++i)
            if (d[i] >= 0x80) return 0;
        return len;
    }

    template <class Visit>
    bool scanTransaction(const uint8_t* d, uint32_t n, Visit visit) const {
        for (uint32_t pos = 0; pos < n;) {
            if (d[pos] >= 0xF8) {
                visit(pos, 1, isHighPriorityMsg(d + pos, 1), true);
                ++pos;
                continue;
            }
            if (d[pos] == 0xF0) {
                uint32_t i = pos + 1;
                bool ended = false;
                for (; i < n; ++i) {
                    if (d[i] == 0xF7) {
                        visit(pos, i - pos + 1, false, false);
                        pos = i + 1;
                        ended = true;
                        break;
                    }
                    if (d[i] >= 0xF8) {
                        continue;
                    } else if (d[i] >= 0x80) {
                        return false;
                    }
                }
                if (!ended) return false;
                continue;
            }
            const uint32_t len = messageLength(d + pos, n - pos);
            if (len == 0) return false;
            visit(pos, len, isHighPriorityMsg(d + pos, len), false);
            pos += len;
        }
        return true;
    }

    void recordDrop(bool high) {
        if (high) { ++hiDropped; ++hiDroppedTotal; }
        else { ++loDropped; ++loDroppedTotal; }
    }

    void enqueueSegment(const uint8_t* d, uint32_t n, bool high, uint32_t nowUs) {
        uint8_t* dst = high ? hiBuf : buf;
        const uint32_t size = high ? kHiSize : kSize;
        volatile uint32_t& h = high ? hiHead : head;
        volatile uint32_t& dh = high ? hiDescHead : loDescHead;
        if (high && n == 1 && d[0] >= 0xF8) ++rtPendingCount;
        for (uint32_t i = 0; i < n; ++i) {
            const uint32_t p = h + i;
            dst[p & (size - 1)] = d[i];
            if (d[i] == 0xF8 && !clkPending) {
                clkPending = true;
                clkPos = p;
                clkQueueHigh = high;
                clkAtUs = nowUs;
            }
        }
        h = h + n;
        Descriptor& desc = high ? hiDesc[dh & (kHiDescSize - 1)]
                                : loDesc[dh & (kLoDescSize - 1)];
        desc.start = h - n;
        desc.len = n;
        desc.consumed = false;
        dh = dh + 1;
    }

    // Accept a complete, explicitly framed transmission unit. Rejection leaves
    // both tiers unchanged and increments the responsible tier once.
    bool pushTransaction(const uint8_t* d, uint32_t n, uint32_t nowUs,
                         MidiTxPolicy policy = MidiTxPolicy::kAtomic) {
        if (!d || n == 0) return false;
        if (d[0] < 0x80) {
            recordDrop(false);
            return false;
        }

        if (policy == MidiTxPolicy::kAtomic) {
            bool high = false;
            bool onlyRealtime = true;
            const bool framed = scanTransaction(
                d, n, [&](uint32_t, uint32_t, bool msgHigh, bool realtime) {
                    high = high || msgHigh;
                    if (!realtime) onlyRealtime = false;
                });
            if (!framed) {
                recordDrop(false);
                return false;
            }
            if (!onlyRealtime) {
                const uint32_t room = high ? kHiSize - (hiHead - hiTail)
                                           : kSize - (head - tail);
                const uint32_t descRoom =
                    high ? kHiDescSize - (hiDescHead - hiDescTail)
                         : kLoDescSize - (loDescHead - loDescTail);
                if (n > room || descRoom == 0) {
                    recordDrop(high);
                    return false;
                }
                enqueueSegment(d, n, high, nowUs);
                return true;
            }
        }

        uint32_t hiBytes = 0, loBytes = 0, hiSegments = 0, loSegments = 0;
        bool segmentOpen = false, segmentHigh = false;
        const bool framed = scanTransaction(d, n, [&](uint32_t, uint32_t len, bool high, bool realtime) {
            (high ? hiBytes : loBytes) += len;
            if (!realtime && segmentOpen && segmentHigh == high) return;
            if (high) ++hiSegments;
            else ++loSegments;
            segmentOpen = !realtime;
            segmentHigh = high;
        });
        if (!framed) {
            recordDrop(false);
            return false;
        }

        if (hiBytes > kHiSize - (hiHead - hiTail) ||
            hiSegments > kHiDescSize - (hiDescHead - hiDescTail)) {
            recordDrop(true);
            return false;
        }
        if (loBytes > kSize - (head - tail) ||
            loSegments > kLoDescSize - (loDescHead - loDescTail)) {
            recordDrop(false);
            return false;
        }

        uint32_t segmentStart = 0, segmentLen = 0;
        segmentOpen = false;
        scanTransaction(d, n, [&](uint32_t pos, uint32_t len, bool high, bool realtime) {
            if (segmentOpen && (realtime || segmentHigh != high)) {
                enqueueSegment(d + segmentStart, segmentLen, segmentHigh, nowUs);
                segmentOpen = false;
            }
            if (realtime) {
                enqueueSegment(d + pos, len, high, nowUs);
                return;
            }
            if (!segmentOpen) {
                segmentStart = pos;
                segmentLen = 0;
                segmentHigh = high;
                segmentOpen = true;
            }
            segmentLen += len;
        });
        if (segmentOpen) enqueueSegment(d + segmentStart, segmentLen, segmentHigh, nowUs);
        return true;
    }

    bool push(const uint8_t* d, uint32_t n, uint32_t nowUs) {
        return pushTransaction(d, n, nowUs);
    }

    void retireRealtimeDescriptors() {
        while (hiDescTail != hiDescHead) {
            Descriptor& d = hiDesc[hiDescTail & (kHiDescSize - 1)];
            if (!d.consumed) break;
            if (d.start == hiTail) hiTail = hiTail + d.len;
            ++hiDescTail;
        }
    }

    template <class Put>
    bool popRealtime(Put put, uint32_t nowUs, uint32_t aheadBytes,
                     uint32_t byteUs, uint32_t& byteIndex) {
        if (rtPendingCount == 0) return false;
        retireRealtimeDescriptors();
        for (uint32_t i = hiDescTail; i != hiDescHead; ++i) {
            Descriptor& d = hiDesc[i & (kHiDescSize - 1)];
            if (d.consumed || d.len != 1) continue;
            const uint32_t pos = d.start;
            const uint8_t b = hiBuf[pos & (kHiSize - 1)];
            if (b < 0xF8) continue;
            d.consumed = true;
            --rtPendingCount;
            if (active) ++rtPreemptCount;
            put(b);
            ++byteIndex;
            if (d.start == hiTail) ++hiTail;
            if (b == 0xF8) {
                ++clkCount;
                if (clkPending && clkQueueHigh && clkPos == pos) {
                    const int32_t waited = int32_t(nowUs - clkAtUs);
                    const uint32_t late = (waited > 0 ? uint32_t(waited) : 0u) +
                                           (aheadBytes + byteIndex - 1) * byteUs;
                    if (late > clkLateMaxUs) clkLateMaxUs = late;
                    clkPending = false;
                }
            }
            retireRealtimeDescriptors();
            return true;
        }
        return false;
    }

    // Hands up to `room` bytes to put(b), oldest first. Returns the count.
    // aheadBytes: bytes already waiting in the port's own buffer, byteUs: one
    // byte's time on the wire; a clock's latency includes the bytes before it.
    template <class Put>
    uint32_t pump(uint32_t room, uint32_t nowUs, Put put, uint32_t aheadBytes = 0, uint32_t byteUs = 0) {
        uint32_t n = 0;
        lastPumpedHi = 0;
        lastPumpedLo = 0;
        lastKindCount = 0;
        while (n < room) {
            if (popRealtime(put, nowUs, aheadBytes, byteUs, n)) {
                if (lastKindCount < 64) lastKinds[lastKindCount++] = 1;
                continue;
            }
            if (active && activeRemaining == 0) active = false;
            if (!active) {
                const bool hiWaiting = hiDescTail != hiDescHead;
                const bool loWaiting = loDescTail != loDescHead;
                if (!hiWaiting && !loWaiting) break;
                const bool relief = loWaiting && hiStreak >= kHiPriorityMaxStreak;
                activeHigh = hiWaiting && (!loWaiting || !relief);
                if (activeHigh) {
                    Descriptor& d = hiDesc[hiDescTail & (kHiDescSize - 1)];
                    activePos = d.start;
                    activeRemaining = d.len;
                } else {
                    Descriptor& d = loDesc[loDescTail & (kLoDescSize - 1)];
                    activePos = d.start;
                    activeRemaining = d.len;
                }
                active = true;
            }
            const uint8_t b = activeHigh ? hiBuf[activePos & (kHiSize - 1)]
                                         : buf[activePos & (kSize - 1)];
            put(b);
            ++activePos;
            --activeRemaining;
            ++n;
            if (activeHigh) {
                hiTail = hiTail + 1;
                ++lastPumpedHi;
            } else {
                tail = tail + 1;
                ++lastPumpedLo;
            }
            if (lastKindCount < 64) lastKinds[lastKindCount++] = activeHigh ? 1 : 0;
            if (b == 0xF8) {
                ++clkCount;
                if (clkPending && clkQueueHigh == activeHigh && activePos - 1 == clkPos) {
                    const int32_t waited = int32_t(nowUs - clkAtUs);
                    const uint32_t late = (waited > 0 ? uint32_t(waited) : 0u) +
                                           (aheadBytes + n - 1) * byteUs;
                    if (late > clkLateMaxUs) clkLateMaxUs = late;
                    clkPending = false;
                }
            }
            if (activeRemaining == 0) {
                active = false;
                if (activeHigh) {
                    hiDescTail = hiDescTail + 1;
                    ++hiStreak;
                } else {
                    loDescTail = loDescTail + 1;
                    hiStreak = 0;
                }
                retireRealtimeDescriptors();
            }
        }
        return n;
    }

    template <class Put>
    uint32_t pumpDin(uint32_t hiRoom, uint32_t loRoom, uint32_t totalRoom, uint32_t nowUs, Put put,
                     uint32_t aheadBytes = 0, uint32_t byteUs = 0) {
        uint32_t n = 0;
        lastPumpedHi = 0;
        lastPumpedLo = 0;
        lastKindCount = 0;
        const uint32_t limit = hiRoom + loRoom < totalRoom ? hiRoom + loRoom : totalRoom;
        while (n < limit) {
            if (hiRoom > 0 && popRealtime(put, nowUs, aheadBytes, byteUs, n)) {
                --hiRoom;
                if (lastKindCount < 64) lastKinds[lastKindCount++] = 1;
                ++lastPumpedHi;
                continue;
            }
            if (active && activeRemaining == 0) active = false;
            if (!active) {
                const bool hiWaiting = (hiDescTail != hiDescHead) && hiRoom > 0;
                const bool loWaiting = (loDescTail != loDescHead) && loRoom > 0;
                if (!hiWaiting && !loWaiting) break;
                const bool relief = loWaiting && hiStreak >= kHiPriorityMaxStreak;
                activeHigh = hiWaiting && (!loWaiting || !relief);
                if (activeHigh) {
                    Descriptor& d = hiDesc[hiDescTail & (kHiDescSize - 1)];
                    activePos = d.start;
                    activeRemaining = d.len;
                } else {
                    Descriptor& d = loDesc[loDescTail & (kLoDescSize - 1)];
                    activePos = d.start;
                    activeRemaining = d.len;
                }
                active = true;
            }
            if (activeHigh ? hiRoom == 0 : loRoom == 0) break;
            const uint8_t b = activeHigh ? hiBuf[activePos & (kHiSize - 1)]
                                         : buf[activePos & (kSize - 1)];
            put(b);
            ++activePos;
            --activeRemaining;
            if (activeHigh) {
                hiTail = hiTail + 1;
                --hiRoom;
                ++lastPumpedHi;
            } else {
                tail = tail + 1;
                --loRoom;
                ++lastPumpedLo;
            }
            if (lastKindCount < 64) lastKinds[lastKindCount++] = activeHigh ? 1 : 0;
            ++n;
            if (b == 0xF8) {
                ++clkCount;
                if (clkPending && clkQueueHigh == activeHigh && activePos - 1 == clkPos) {
                    const int32_t waited = int32_t(nowUs - clkAtUs);
                    const uint32_t late = (waited > 0 ? uint32_t(waited) : 0u) +
                                           (aheadBytes + n - 1) * byteUs;
                    if (late > clkLateMaxUs) clkLateMaxUs = late;
                    clkPending = false;
                }
            }
            if (activeRemaining == 0) {
                active = false;
                if (activeHigh) hiDescTail = hiDescTail + 1;
                else loDescTail = loDescTail + 1;
                if (activeHigh) ++hiStreak;
                else hiStreak = 0;
                retireRealtimeDescriptors();
            }
        }
        return n;
    }

    // Window statistics for the telemetry line; reset on read.
    void takeClockStats(uint32_t* lateMaxUs, uint32_t* count) {
        *lateMaxUs = clkLateMaxUs;
        *count = clkCount;
        clkLateMaxUs = 0;
        clkCount = 0;
    }
};

}  // namespace hal
}  // namespace ot
