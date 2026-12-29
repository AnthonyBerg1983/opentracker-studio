// OpenTracker -- MIDI DIN (UART4 = Teensy Serial5) and USB-MIDI device (spec 01 §8, §9).
#pragma once

#include <stdint.h>
#include "hal_api.h"
#include "midi_txq.h"

namespace ot {
namespace hal {

class MidiPorts final : public IMidiPort {
public:
    void init();
    void setTxPriorityMode(uint8_t globalMode, uint32_t channelPriority) override;
    // Main-loop drain of the TX queues (called from hal::service()).
    void service();
    // DIN only, as much as the UART ring takes (never waits). Also called at
    // the end of every audio block (audio TX ISR), so MIDI clock out keeps
    // the block timing while the main loop is busy (a screen's first frame,
    // a sample loaded for a pad audition). Any context.
    void pumpDin();
    // DIN MIDI clock (0xF8) latency since the last call: the longest time
    // from queued to handed to the UART (us) and the clocks sent.
    void takeDinClockStats(uint32_t* lateMaxUs, uint32_t* count);
    // Safe from any context incl. the audio DMA ISR (App::preBlock -> sequencer ->
    // engine MIDI out): only copies into a queue. false + drop count on overflow.
    bool send(MidiPortId port, const uint8_t* data, uint32_t len) override;
    bool sendTransaction(MidiPortId port, const uint8_t* data, uint32_t len,
                         MidiTxPolicy policy = MidiTxPolicy::kAtomic) override;
    uint32_t dropped() const { return dropped_ + txq_[0].dropped() + txq_[1].dropped(); }
    uint32_t receive(MidiPortId port, uint8_t* dst, uint32_t cap) override;

private:
    // Raw byte stream -> USB-MIDI event packets (USB Device Class for MIDI 1.0 §4).
    void usbEncode(uint8_t b);
    void usbEmit(uint8_t cin, uint8_t b0, uint8_t b1, uint8_t b2);

    template <class Count>
    static void retireDinOutstandingState(
        uint32_t now, uint32_t& atUs, uint32_t& head, uint32_t& tail,
        uint8_t* kinds, uint32_t size, Count& high, Count& low,
        uint32_t byteUs) {
        if (atUs == 0) atUs = now;
        if (tail == head) {
            atUs = now;
        } else {
            const int32_t elapsed = int32_t(now - atUs);
            if (elapsed > 0) {
                const uint32_t completed = uint32_t(elapsed) / byteUs;
                for (uint32_t i = 0;
                     i < completed && tail != head; ++i) {
                    const uint8_t kind = kinds[tail & (size - 1)];
                    tail = tail + 1;
                    if (kind) --high;
                    else --low;
                }
                if (tail == head) atUs = now;
                else if (completed) atUs = atUs + completed * byteUs;
            }
        }
    }

    void retireDinOutstanding(uint32_t now) {
        retireDinOutstandingState(now, dinOutstandingAtUs_, dinOutstandingHead_,
                                  dinOutstandingTail_, dinOutstandingKind_,
                                  kDinOutstandingSize, dinOutstandingHi_,
                                  dinOutstandingLo_, kDinByteUs);
    }

    uint8_t txStatus_ = 0;      // running status of the stream being encoded
    uint8_t txBuf_[3] = {};
    uint8_t txLen_ = 0;
    uint8_t txNeed_ = 0;
    bool txSysex_ = false;

    // TX queues, one per port: multi-producer (ISR + main) via a short IRQ-off
    // section. DIN: pumpDin() (block end + main loop, IRQs off); USB: service().
    MidiTxQueue txq_[2];
    static constexpr uint32_t kDinByteUs = 320;   // 10 bits at 31250 Bd
    volatile uint32_t dropped_ = 0;
    static constexpr uint32_t kLoUartMaxAhead = 10;
    static constexpr uint32_t kHiUartMaxAhead = 24;
    static_assert(kLoUartMaxAhead + kHiUartMaxAhead <= 64,
                  "lastKinds buffer too small");
    volatile uint32_t dinOutstandingLo_ = 0;
    volatile uint32_t dinOutstandingHi_ = 0;
    uint32_t dinOutstandingAtUs_ = 0;
    static constexpr uint32_t kDinOutstandingSize = 64;
    uint8_t dinOutstandingKind_[kDinOutstandingSize] = {};
    uint32_t dinOutstandingHead_ = 0, dinOutstandingTail_ = 0;

    uint8_t rxPend_[3] = {};    // bytes of a received USB packet not yet handed out
    uint8_t rxPendLen_ = 0, rxPendPos_ = 0;
};

}  // namespace hal
}  // namespace ot
