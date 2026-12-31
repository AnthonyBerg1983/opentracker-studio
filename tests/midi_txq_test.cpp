// MIDI TX queue (src/hal/midi_txq.h): bounded pumping and the MIDI clock
// latency the telemetry line reports (DIN clock out jitter, user report:
// clock to a Mother-32 / DFAM wobbles on screen changes and pad auditions).
#include "test.h"

#include <vector>

#include "hal/midi_txq.h"
#define private public
#include "hal/midi_ports.h"
#undef private

using ot::hal::MidiTxQueue;
using ot::hal::MidiPorts;
using ot::MidiTxPolicy;

TEST(pump_hands_out_at_most_room_bytes_in_order) {
    static MidiTxQueue q;
    q = MidiTxQueue{};
    const uint8_t note[3] = {0x90, 60, 100};
    CHECK(q.push(note, 3, 0));
    std::vector<uint8_t> out;
    auto put = [&](uint8_t b) { out.push_back(b); };
    CHECK_EQ(q.pump(0, 0, put), 0u);
    CHECK_EQ(q.pump(2, 0, put), 2u);
    CHECK_EQ(q.pump(8, 0, put), 1u);
    CHECK(out == std::vector<uint8_t>({0x90, 60, 100}));
    CHECK_EQ(q.used(), 0u);
}

TEST(push_refuses_what_does_not_fit) {
    static MidiTxQueue q;
    q = MidiTxQueue{};
    static uint8_t big[MidiTxQueue::kSize];
    for (uint8_t& b : big) b = 0xF6;
    CHECK(q.push(big, MidiTxQueue::kSize, 0));
    const uint8_t one = 0xF0;
    CHECK(!q.push(&one, 1, 0));
    CHECK_EQ(q.used(), MidiTxQueue::kSize);
}

TEST(clock_latency_is_measured_from_queue_to_port) {
    static MidiTxQueue q;
    q = MidiTxQueue{};
    auto put = [](uint8_t) {};
    const uint8_t clk = 0xF8;
    CHECK(q.push(&clk, 1, 1000));
    q.pump(4, 1500, put);   // sent at the block end: 500 us
    CHECK(q.push(&clk, 1, 2000));
    CHECK(q.push(&clk, 1, 2100));
    q.pump(4, 32000, put);  // held by a 30 ms main-loop pass
    uint32_t late = 0, n = 0;
    q.takeClockStats(&late, &n);
    CHECK_EQ(late, 30000u);
    CHECK_EQ(n, 3u);
    q.takeClockStats(&late, &n);
    CHECK_EQ(late, 0u);
    CHECK_EQ(n, 0u);
}

TEST(clock_latency_counts_the_bytes_ahead_on_the_wire) {
    static MidiTxQueue q;
    q = MidiTxQueue{};
    auto put = [](uint8_t) {};
    const uint8_t msg[4] = {0x90, 60, 100, 0xF8};   // a note, then the clock
    CHECK(q.push(msg, 4, 1000));
    // Pumped at once, but 10 bytes already in the UART ring and the note's
    // 3 before it: the clock leaves 13 bytes (13 x 320 us) later.
    q.pump(64, 1000, put, 10, 320);
    uint32_t late = 0, n = 0;
    q.takeClockStats(&late, &n);
    CHECK_EQ(late, 13u * 320u);
    CHECK_EQ(n, 1u);
}

TEST(clock_queued_after_the_pump_read_the_time_counts_as_not_late) {
    // The pump reads the time, then an ISR queues a clock before the pump
    // masks IRQs: that clock's stamp is newer than the pump's time (device
    // log: "late max 4294967.279 ms").
    static MidiTxQueue q;
    q = MidiTxQueue{};
    auto put = [](uint8_t) {};
    const uint8_t clk = 0xF8;
    CHECK(q.push(&clk, 1, 5017));
    q.pump(64, 5000, put);
    uint32_t late = 0, n = 0;
    q.takeClockStats(&late, &n);
    CHECK_EQ(late, 0u);
    CHECK_EQ(n, 1u);
}

TEST(channel_priority_modes_resolve_independently) {
    static MidiTxQueue q;
    q = MidiTxQueue{};
    q.globalPriority = 1;
    q.channelPriority = (2u << 2) | (3u << 6);  // CH2=Notes & Mod, CH4=Strict FIFO
    CHECK_EQ(q.modeForChannel(0), 0u);
    CHECK_EQ(q.modeForChannel(1), 2u);
    CHECK_EQ(q.modeForChannel(3), 3u);
    CHECK_EQ(q.priorityModeForStatus(0x91), 2u);
    CHECK_EQ(q.priorityModeForStatus(0xB2), 0u);
    CHECK_EQ(q.priorityModeForStatus(0xE3), 3u);
    CHECK_EQ(q.priorityModeForStatus(0xF8), 1u);
    CHECK_EQ(q.priorityModeForStatus(0xF0), 3u);
    CHECK(!q.push(nullptr, 0, 0));
}

TEST(transaction_queue_prefers_high_and_preserves_transaction_boundaries) {
    static MidiTxQueue q;
    q = MidiTxQueue{};
    const uint8_t nrpn[12] = {0xB0,99,1, 0xB0,98,2, 0xB0,6,3, 0xB0,38,4};
    const uint8_t sysex[5] = {0xF0,0x7D,0x01,0x02,0xF7};
    CHECK(q.pushTransaction(nrpn, sizeof(nrpn), 0));
    CHECK(q.pushTransaction(sysex, sizeof(sysex), 0));
    std::vector<uint8_t> out;
    CHECK_EQ(q.pump(12, 0, [&](uint8_t b) { out.push_back(b); }), 12u);
    CHECK(out == std::vector<uint8_t>(nrpn, nrpn + sizeof(nrpn)));
    out.clear();
    CHECK_EQ(q.pump(5, 0, [&](uint8_t b) { out.push_back(b); }), 5u);
    CHECK(out == std::vector<uint8_t>(sysex, sysex + sizeof(sysex)));
}

TEST(priority_queue_reports_tier_drops_and_starvation_fairness) {
    static MidiTxQueue q;
    q = MidiTxQueue{};
    static uint8_t hi[MidiTxQueue::kHiSize];
    static uint8_t lo[MidiTxQueue::kSize];
    for (uint32_t i = 0; i < 252; i += 3) {
        hi[i] = 0x90;
        hi[i + 1] = 60;
        hi[i + 2] = 100;
    }
    hi[252] = 0xC0; hi[253] = 1; hi[254] = 0xC0; hi[255] = 2;
    for (uint8_t& b : lo) b = 0xF6;
    CHECK(q.pushTransaction(hi, MidiTxQueue::kHiSize, 0));
    const uint8_t clock = 0xF8;
    CHECK(!q.pushTransaction(&clock, 1, 0));
    CHECK(q.pushTransaction(lo, MidiTxQueue::kSize, 0));
    CHECK(!q.pushTransaction(lo, 1, 0));
    CHECK_EQ(q.dropped(), 2u);
    uint32_t hiDrops = 0, loDrops = 0;
    q.takeDropStats(&hiDrops, &loDrops);
    CHECK_EQ(hiDrops, 1u);
    CHECK_EQ(loDrops, 1u);
    CHECK_EQ(q.dropped(), 2u);
}

TEST(active_transaction_is_continued_before_other_transactions) {
    static MidiTxQueue q;
    q = MidiTxQueue{};
    uint8_t sysex[48] = {0xF0};
    sysex[47] = 0xF7;
    uint8_t clock = 0xF8;
    CHECK(q.pushTransaction(sysex, sizeof(sysex), 0));
    CHECK(q.pushTransaction(&clock, 1, 10));
    std::vector<uint8_t> out;
    CHECK_EQ(q.pump(12, 0, [&](uint8_t b) { out.push_back(b); }), 12u);
    CHECK_EQ(out.size(), 12u);
    CHECK(out[0] == 0xF8);   // Clock preempts the low-priority Sysex transaction
    CHECK_EQ(out[1], 0xF0);
    CHECK_EQ(q.pump(64, 0, [&](uint8_t b) { out.push_back(b); }), 37u);
}

TEST(system_realtime_preserves_active_nrpn_transaction) {
    static MidiTxQueue q;
    q = MidiTxQueue{};
    const uint8_t nrpn[9] = {0xB0,99,1, 0xB0,98,2, 0xB0,6,3};
    const uint8_t clock = 0xF8;
    CHECK(q.pushTransaction(nrpn, sizeof(nrpn), 100));
    CHECK(q.pushTransaction(&clock, 1, 200));
    std::vector<uint8_t> out;
    CHECK_EQ(q.pump(64, 300, [&](uint8_t b) { out.push_back(b); }), 10u);
    CHECK_EQ(out.size(), 10u);
    CHECK(out[0] == 0xF8);
    for (uint32_t i = 0; i < sizeof(nrpn); ++i)
        CHECK_EQ(out[i + 1], nrpn[i]);
}

TEST(realtime_pending_counter_tracks_enqueue_and_drain) {
    MidiTxQueue q;
    const uint8_t realtime[] = {0xF8, 0xFA, 0xFC};
    CHECK_EQ(q.rtPendingCount, 0u);
    const uint8_t note[] = {0x90, 60, 100};
    CHECK(q.pushTransaction(note, sizeof(note), 0));
    CHECK_EQ(q.rtPendingCount, 0u);
    for (uint8_t byte : realtime) {
        CHECK(q.pushTransaction(&byte, 1, 0));
    }
    CHECK_EQ(q.rtPendingCount, 3u);
    std::vector<uint8_t> out;
    CHECK_EQ(q.pump(1, 0, [&](uint8_t b) { out.push_back(b); }), 1u);
    CHECK_EQ(q.rtPendingCount, 2u);
    CHECK_EQ(q.pump(2, 0, [&](uint8_t b) { out.push_back(b); }), 2u);
    CHECK(out == std::vector<uint8_t>(realtime, realtime + 3));
    CHECK_EQ(q.rtPendingCount, 0u);

    const uint8_t bundled[] = {0xFA, 0xF8};
    CHECK(q.pushTransaction(bundled, sizeof(bundled), 0));
    CHECK_EQ(q.rtPendingCount, 2u);
    out.clear();
    CHECK_EQ(q.pump(2, 0, [&](uint8_t b) { out.push_back(b); }), 2u);
    CHECK(out == std::vector<uint8_t>(bundled, bundled + 2));
    CHECK_EQ(q.rtPendingCount, 0u);
}

TEST(din_pump_realtime_respects_pacing_budgets) {
    static MidiTxQueue q;
    q = MidiTxQueue{};
    uint8_t sysex[48] = {0xF0};
    sysex[47] = 0xF7;
    const uint8_t clock = 0xF8;
    CHECK(q.pushTransaction(sysex, sizeof(sysex), 100));
    CHECK(q.pushTransaction(&clock, 1, 200));
    std::vector<uint8_t> out;
    CHECK_EQ(q.pumpDin(24, 10, 34, 300,
                       [&](uint8_t b) { out.push_back(b); }), 11u);
    CHECK_EQ(out.size(), 11u);
    CHECK(out[0] == 0xF8);
    CHECK(out[1] == 0xF0);
}

TEST(multiple_realtime_bytes_and_clock_telemetry) {
    static MidiTxQueue q;
    q = MidiTxQueue{};
    const uint8_t clocks[3] = {0xF8, 0xF8, 0xF8};
    CHECK(q.pushTransaction(clocks, 1, 100));
    CHECK(q.pushTransaction(clocks + 1, 1, 200));
    CHECK(q.pushTransaction(clocks + 2, 1, 300));
    std::vector<uint8_t> out;
    CHECK_EQ(q.pump(3, 1000, [&](uint8_t b) { out.push_back(b); },
                   0, 320), 3u);
    CHECK(out == std::vector<uint8_t>({0xF8, 0xF8, 0xF8}));
    CHECK_EQ(q.clkCount, 3u);
}

TEST(priority_classification_uses_complete_channel_messages) {
    MidiTxQueue balanced;
    balanced = MidiTxQueue{};
    balanced.channelPriority = 0;
    CHECK(balanced.isHighPriorityMsg((const uint8_t*)"\x90\x40\x64", 3));
    CHECK(balanced.isHighPriorityMsg((const uint8_t*)"\xE2\x00\x40", 3));
    CHECK(!balanced.isHighPriorityMsg((const uint8_t*)"\xB1\x01\x40", 3));
    MidiTxQueue clock;
    clock = MidiTxQueue{};
    clock.globalPriority = 1;
    clock.channelPriority = 1;
    CHECK(!clock.isHighPriorityMsg((const uint8_t*)"\x90\x40\x64", 3));
    CHECK(clock.isHighPriorityMsg((const uint8_t*)"\xF8", 1));
    MidiTxQueue notes;
    notes = MidiTxQueue{};
    notes.channelPriority = 0xaaaaaaaa;
    CHECK(notes.isHighPriorityMsg((const uint8_t*)"\xB1\x01\x40", 3));
    CHECK(notes.isHighPriorityMsg((const uint8_t*)"\xB1\x40\x40", 3));
    CHECK(!notes.isHighPriorityMsg((const uint8_t*)"\xB1\x74\x40", 3));
    CHECK(!notes.isHighPriorityMsg((const uint8_t*)"\xF0\x01\x02\xF7", 4));
}

TEST(descriptor_capacity_is_enforced_independently) {
    static MidiTxQueue q;
    q = MidiTxQueue{};
    const uint8_t lo = 0xF6;
    for (uint32_t i = 0; i < MidiTxQueue::kLoDescSize; ++i)
        CHECK(q.pushTransaction(&lo, 1, i));
    CHECK(!q.pushTransaction(&lo, 1, 100));
    uint32_t hiDrops = 0, loDrops = 0;
    q.takeDropStats(&hiDrops, &loDrops);
    CHECK_EQ(loDrops, 1u);
}

TEST(realtime_consumed_descriptor_waits_for_preceding_bytes) {
    static MidiTxQueue q;
    q = MidiTxQueue{};
    const uint8_t note[3] = {0x90,60,100};
    const uint8_t clock = 0xF8;
    CHECK(q.pushTransaction(note, sizeof(note), 100));
    CHECK(q.pushTransaction(&clock, 1, 200));
    CHECK_EQ(q.hiUsed(), 4u);
    std::vector<uint8_t> out;
    CHECK_EQ(q.pump(1, 300, [&](uint8_t b) { out.push_back(b); }), 1u);
    CHECK(out[0] == 0xF8);
    CHECK_EQ(q.hiUsed(), 4u);  // Clock storage waits behind Note On reclamation
    CHECK_EQ(q.pump(3, 400, [&](uint8_t b) { out.push_back(b); }), 3u);
    CHECK_EQ(q.hiUsed(), 0u);
}

TEST(realtime_descriptor_reclaims_across_byte_ring_wraparound) {
    static MidiTxQueue q;
    q = MidiTxQueue{};
    uint8_t note[198] = {};
    for (uint32_t i = 0; i < sizeof(note); i += 3) {
        note[i] = 0x90;
        note[i + 1] = 60;
        note[i + 2] = 100;
    }
    const uint8_t clock = 0xF8;
    CHECK(q.pushTransaction(note, sizeof(note), 100));
    CHECK(q.pushTransaction(&clock, 1, 200));
    std::vector<uint8_t> out;
    CHECK_EQ(q.pump(1, 400, [&](uint8_t b) { out.push_back(b); }), 1u);
    CHECK(out[0] == 0xF8);
    CHECK_EQ(q.pump(198, 500, [&](uint8_t b) { out.push_back(b); }), 198u);
    CHECK_EQ(q.hiUsed(), 0u);
    CHECK(q.pushTransaction(note, sizeof(note), 600));
    CHECK(q.pushTransaction(&clock, 1, 700));
    out.clear();
    CHECK_EQ(q.pump(1, 800, [&](uint8_t b) { out.push_back(b); }), 1u);
    CHECK(out[0] == 0xF8);
    CHECK_EQ(q.pump(198, 900, [&](uint8_t b) { out.push_back(b); }), 198u);
    CHECK_EQ(q.hiUsed(), 0u);
}

TEST(running_status_unframed_payload_is_rejected) {
    MidiTxQueue q;
    const uint8_t data[2] = {0x3C, 0x64};
    CHECK(!q.pushTransaction(data, sizeof data, 0));
    CHECK_EQ(q.loDropped, 1u);
    CHECK_EQ(q.loDroppedTotal, 1u);
}

TEST(mixed_channel_transaction_does_not_inherit_priority) {
    MidiTxQueue q;
    q.channelPriority = uint32_t(1) << 2;  // CH1 Balanced, CH2 Clock First
    const uint8_t bundle[] = {
        0x90, 0x3C, 0x64,
        0x91, 0x40, 0x64,
        0xB1, 0x01, 0x40,
    };
    CHECK(q.pushTransaction(bundle, sizeof bundle, 0, MidiTxPolicy::kSplittable));
    CHECK_EQ(q.hiUsed(), 3u);
    CHECK_EQ(q.loUsed(), 6u);
    std::vector<uint8_t> out;
    q.pump(9, 0, [&](uint8_t b) { out.push_back(b); });
    const std::vector<uint8_t> expected = {
        0x90, 0x3C, 0x64,
        0x91, 0x40, 0x64,
        0xB1, 0x01, 0x40,
    };
    CHECK(out == expected);
}

TEST(atomic_transaction_preserves_mixed_priority_message_order) {
    MidiTxQueue q;
    q.channelPriority = 1;  // CH1 Clock First, CH2 Balanced
    const uint8_t bundle[] = {
        0x90, 60, 100,
        0x91, 61, 100,
        0xB0, 1, 64,
    };
    CHECK(q.pushTransaction(bundle, sizeof bundle, 0));
    CHECK_EQ(q.hiUsed(), sizeof bundle);
    CHECK_EQ(q.loUsed(), 0u);
    std::vector<uint8_t> out;
    q.pump(sizeof bundle, 0, [&](uint8_t b) { out.push_back(b); });
    CHECK(out == std::vector<uint8_t>(bundle, bundle + sizeof bundle));
}

TEST(realtime_preempts_active_sysex_at_byte_boundary) {
    MidiTxQueue q;
    const uint8_t sysex[] = {0xF0, 1, 2, 3, 4, 0xF7};
    CHECK(q.pushTransaction(sysex, sizeof sysex, 0));
    CHECK_EQ(q.pump(1, 100, [&](uint8_t) {}), 1u);
    const uint8_t clock = 0xF8;
    CHECK(q.pushTransaction(&clock, 1, 100));
    std::vector<uint8_t> out;
    q.pump(16, 200, [&](uint8_t b) { out.push_back(b); });
    CHECK(out[0] == 0xF8);
    CHECK_EQ(q.rtPreemptCount, 1u);
}

TEST(realtime_embedded_in_sysex_preserves_sysex_order) {
    MidiTxQueue q;
    const uint8_t sysex[] = {0xF0, 1, 2, 0xF8, 3, 4, 0xF7};
    CHECK(q.pushTransaction(sysex, sizeof sysex, 0, MidiTxPolicy::kSplittable));
    CHECK_EQ(q.hiUsed(), 0u);
    CHECK_EQ(q.loUsed(), 7u);
    std::vector<uint8_t> out;
    q.pump(sizeof sysex, 0, [&](uint8_t b) { out.push_back(b); });
    CHECK(out == std::vector<uint8_t>(sysex, sysex + sizeof sysex));
}

TEST(pump_din_budget_fallback_and_multi_pump_continuation) {
    MidiTxQueue q;
    const uint8_t high[3] = {0x90, 60, 100};
    const uint8_t low[3] = {0xB0, 2, 3};
    CHECK(q.pushTransaction(high, sizeof high, 0));
    CHECK(q.pushTransaction(low, sizeof low, 0));
    std::vector<uint8_t> out;
    CHECK_EQ(q.pumpDin(0, 2, 2, 0, [&](uint8_t b) { out.push_back(b); }), 2u);
    CHECK(out == std::vector<uint8_t>(low, low + 2));
    CHECK_EQ(q.pumpDin(0, 0, 8, 0, [&](uint8_t b) { out.push_back(b); }), 0u);
    CHECK_EQ(q.pumpDin(3, 1, 4, 0, [&](uint8_t b) { out.push_back(b); }), 4u);
    CHECK(out == std::vector<uint8_t>({0xB0, 2, 3, 0x90, 60, 100}));
}

TEST(per_channel_10_case_wire_order_matrix) {
    struct Case {
        uint32_t table;
        uint32_t highBytes;
        bool ch2First;
    };
    const Case cases[] = {
        {0, 6, false},
        {1, 3, true},
        {uint32_t(3) << 2, 3, false},
        {0x55555555u ^ (uint32_t(1) << 0) ^ (uint32_t(1) << 6), 3, false},
        {0x55555555u ^ (uint32_t(1) << 2), 3, true},
        {0x55555555u, 0, false},
        {0xaaaaaaaa, 6, false},
        {0xffffffffu, 0, false},
        {0xaaaaaaaa ^ (uint32_t(3) << 30), 6, false},
        {uint32_t(2) << 4, 6, false},
    };
    for (const Case& c : cases) {
        MidiTxQueue din, usb;
        din.channelPriority = c.table;
        usb.channelPriority = c.table;
        const uint8_t ch1[] = {0x90, 60, 100};
        const uint8_t ch2[] = {0x91, 61, 100};
        CHECK(din.pushTransaction(ch1, sizeof ch1, 0));
        CHECK(din.pushTransaction(ch2, sizeof ch2, 0));
        CHECK(usb.pushTransaction(ch1, sizeof ch1, 0));
        CHECK(usb.pushTransaction(ch2, sizeof ch2, 0));
        std::vector<uint8_t> dinOut, usbOut;
        din.pumpDin(8, 8, 16, 0, [&](uint8_t b) { dinOut.push_back(b); });
        usb.pump(16, 0, [&](uint8_t b) { usbOut.push_back(b); });
        CHECK(dinOut == usbOut);
        CHECK_EQ(din.lastPumpedHi, c.highBytes);
        CHECK(dinOut == std::vector<uint8_t>(
            c.ch2First
                ? std::initializer_list<uint8_t>{0x91, 61, 100, 0x90, 60, 100}
                : std::initializer_list<uint8_t>{0x90, 60, 100, 0x91, 61, 100}));
        CHECK_EQ(din.hiUsed(), 0u);
        CHECK_EQ(din.loUsed(), 0u);
    }
}

TEST(din_idle_reset_and_micros_wraparound_accounting) {
    uint32_t at = 0, head = 0, tail = 0, high = 0, low = 0;
    uint8_t kinds[64] = {};
    auto retire = [&](uint32_t now) {
        MidiPorts::retireDinOutstandingState(now, at, head, tail, kinds, 64,
                                             high, low, 320);
    };
    retire(1000);
    kinds[head++ & 63] = 0;
    ++low;
    retire(1319);
    CHECK_EQ(low, 1u);
    retire(1320);
    CHECK_EQ(low, 0u);
    CHECK_EQ(at, 1320u);

    retire(900000);
    kinds[head++ & 63] = 1;
    ++high;
    retire(900319);
    CHECK_EQ(high, 1u);
    retire(900320);
    CHECK_EQ(high, 0u);

    retire(UINT32_MAX - 100);
    kinds[head++ & 63] = 0;
    ++low;
    retire(218);
    CHECK_EQ(low, 1u);
    retire(219);
    CHECK_EQ(low, 0u);
}
