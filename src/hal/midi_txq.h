// OpenTracker -- MIDI TX byte queue of one port (MidiPorts). Platform
// independent (host tests). Producers: MidiPorts::send() from any context, in
// a short IRQ-off section. Consumers: pump(), also with IRQs off, so the audio
// block end and the main loop can both drain the DIN port.
#pragma once

#include <stdint.h>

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
    };
    uint8_t buf[kSize];
    volatile uint32_t head = 0, tail = 0;
    uint8_t hiBuf[kHiSize];
    volatile uint32_t hiHead = 0, hiTail = 0;
    Descriptor loDesc[kLoDescSize] = {};
    Descriptor hiDesc[kHiDescSize] = {};
    volatile uint32_t loDescHead = 0, loDescTail = 0;
    volatile uint32_t hiDescHead = 0, hiDescTail = 0;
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
    struct ClockRecord {
        uint32_t pos;
        uint32_t atUs;
        bool high;
        bool pending;
    };
    static constexpr uint32_t kClockRecordSize = 64;
    ClockRecord clockRecords[kClockRecordSize] = {};
    volatile uint32_t clockHead = 0, clockTail = 0;
    uint32_t clkLateMaxUs = 0, clkCount = 0;

    uint32_t used() const { return head - tail; }
    uint32_t hiUsed() const { return hiHead - hiTail; }
    uint32_t loUsed() const { return used(); }
    void takeDropStats(uint32_t* hi, uint32_t* lo) {
        if (hi) { *hi = hiDropped; hiDropped = 0; }
        if (lo) { *lo = loDropped; loDropped = 0; }
    }

    // Accept a complete transmission unit. Rejection leaves both tiers
    // unchanged and increments the tier's drop counter once.
    bool pushTransaction(const uint8_t* d, uint32_t n, uint32_t nowUs) {
        if (!d || n == 0) return false;
        const bool high = isHighPriorityMsg(d, n);
        uint8_t* dst = high ? hiBuf : buf;
        const uint32_t size = high ? kHiSize : kSize;
        volatile uint32_t& h = high ? hiHead : head;
        const uint32_t t = high ? hiTail : tail;
        volatile uint32_t& dh = high ? hiDescHead : loDescHead;
        volatile uint32_t& dt = high ? hiDescTail : loDescTail;
        const uint32_t descSize = high ? kHiDescSize : kLoDescSize;
        if (n > size - (h - t) || dh - dt >= descSize) {
            if (high) ++hiDropped; else ++loDropped;
            return false;
        }
        for (uint32_t i = 0; i < n; ++i) {
            const uint32_t p = h + i;
            dst[p & (size - 1)] = d[i];
            if (d[i] == 0xF8 && !clkPending) {
                clkPending = true;
                clkPos = p;
                clkQueueHigh = high;
                clkAtUs = nowUs;
            }
            if (d[i] == 0xF8 && clockHead - clockTail < kClockRecordSize) {
                ClockRecord& record =
                    clockRecords[clockHead & (kClockRecordSize - 1)];
                record.pos = p;
                record.atUs = nowUs;
                record.high = high;
                record.pending = true;
                clockHead = clockHead + 1;
            }
        }
        h = h + n;
        Descriptor& desc = high ? hiDesc[dh & (kHiDescSize - 1)]
                                : loDesc[dh & (kLoDescSize - 1)];
        desc.start = h - n;
        desc.len = n;
        dh = dh + 1;
        return true;
    }

    bool push(const uint8_t* d, uint32_t n, uint32_t nowUs) {
        return pushTransaction(d, n, nowUs);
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
                for (uint32_t r = clockTail; r != clockHead; ++r) {
                    ClockRecord& record =
                        clockRecords[r & (kClockRecordSize - 1)];
                    if (record.pending && record.high == activeHigh &&
                        record.pos == activePos - 1) {
                        record.pending = false;
                        const int32_t waited = int32_t(nowUs - record.atUs);
                        const uint32_t late = waited > 0 ? uint32_t(waited) : 0u;
                        if (late > clkLateMaxUs) clkLateMaxUs = late;
                        while (clockTail != clockHead &&
                               !clockRecords[clockTail & (kClockRecordSize - 1)].pending)
                            clockTail = clockTail + 1;
                        break;
                    }
                }
                for (uint32_t r = clockTail; r != clockHead; ++r) {
                    ClockRecord& record =
                        clockRecords[r & (kClockRecordSize - 1)];
                    if (record.pending && record.high == activeHigh &&
                        record.pos == activePos - 1) {
                        record.pending = false;
                        const int32_t waited = int32_t(nowUs - record.atUs);
                        const uint32_t late = waited > 0 ? uint32_t(waited) : 0u;
                        if (late > clkLateMaxUs) clkLateMaxUs = late;
                        while (clockTail != clockHead &&
                               !clockRecords[clockTail & (kClockRecordSize - 1)].pending)
                            clockTail = clockTail + 1;
                        break;
                    }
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
