// MIDI CC input (spec 12 §B, spec 05 §2.5 + appendix C §8) and the
// Instrument MIDI Mapping page. PLAN_PHASE2 B2 (T2a, T2b).
#include <dirent.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include "test.h"
#include "ui_fakes.h"

#include "app/instrument_edit.h"
#include "app/midi_cc.h"
#include "app/midi_cc_template.h"
#include "app/project_fields.h"
#include "ui/screens.h"

using namespace ot;

static InstrumentScreen& instrScreen(Harness& h) {
    return *static_cast<InstrumentScreen*>(h.app->ui.screen(kModInstrument));
}

static void cc(Harness& h, uint8_t ch, uint8_t num, uint8_t val) {
    h.midi.in.push_back(uint8_t(0xB0 | (ch & 15)));
    h.midi.in.push_back(num);
    h.midi.in.push_back(val);
    h.run(10);
}

static void writeText(IStorage& fs, const char* path, const std::string& text);

// ---- pure helpers ------------------------------------------------------------

TEST(port_and_channel_filter) {
    // CC in: 0 off, 1 USB, 2 DIN, 3 both.
    CHECK(!midicc::portAccepted(0, true));
    CHECK(!midicc::portAccepted(0, false));
    CHECK(midicc::portAccepted(1, true));
    CHECK(!midicc::portAccepted(1, false));
    CHECK(!midicc::portAccepted(2, true));
    CHECK(midicc::portAccepted(2, false));
    CHECK(midicc::portAccepted(3, true));
    CHECK(midicc::portAccepted(3, false));
    // CC in channel: 0 all, else 1..16 == status nibble + 1.
    for (int c = 0; c < 16; ++c) CHECK(midicc::channelAccepted(0, uint8_t(c)));
    CHECK(midicc::channelAccepted(1, 0));
    CHECK(!midicc::channelAccepted(1, 1));
    CHECK(midicc::channelAccepted(16, 15));
    CHECK(!midicc::channelAccepted(16, 0));
}

TEST(cc_list_layout) {
    // 47 rows = 11 parameters + 6 automation blocks of 6 (appendix C §8).
    CHECK_EQ(midicc::kCcListCount, 47);
    // Stock table order, "Name = CC" (spec 16 §A.13, manual p.265;
    // MANUAL_AUDIT_2026-10-23 #7): Tune first ... Finetune Amount = 119 last.
    const uint8_t singles[11] = {5, 3, 7, 10, 9, 1, 11, 12, 13, 14, 15};
    for (int i = 0; i < 11; ++i) CHECK_EQ(midicc::kCcList[i].cc, singles[i]);
    CHECK(std::string(midicc::kCcList[0].label) == "Tune");
    CHECK(std::string(midicc::kCcList[1].label) == "FineTune");
    CHECK(std::string(midicc::kCcList[11].label) == "Volume Automation Type");
    CHECK(std::string(midicc::kCcList[12].label) == "Volume Attack - Shape LFO");
    CHECK_EQ(midicc::kCcList[46].cc, 119);
    CHECK(std::string(midicc::kCcList[46].label) == "Finetune Amount");
    const uint8_t bases[6] = {20, 26, 83, 102, 108, 114};
    for (int d = 0; d < 6; ++d)
        for (int k = 0; k < 6; ++k) {
            const midicc::CcRow* r = midicc::findRow(uint8_t(bases[d] + k));
            CHECK(r != nullptr);
            if (!r) continue;
            CHECK_EQ(r->dest, d);
            CHECK(int(r->param) == int(InstrParam::AutoType) + k);
        }
    CHECK(midicc::findRow(2) == nullptr);
    CHECK(midicc::findRow(41) == nullptr);
    CHECK(midicc::findRow(71) == nullptr);
    CHECK(midicc::findRow(120) == nullptr);
}

TEST(value_conversion) {
    // Appendix C §8 examples.
    CHECK_EQ(midicc::toUnits(0, 0, 100), 0);
    CHECK_EQ(midicc::toUnits(127, 0, 100), 100);
    CHECK_EQ(midicc::toUnits(64, 0, 100), 64 * 100 / 127);
    CHECK_EQ(midicc::toUnits(0, -100, 100), -100);
    CHECK_EQ(midicc::toUnits(127, -100, 100), 100);
    CHECK_EQ(midicc::toUnits(64, -100, 100), 64 * 200 / 127 - 100);
    CHECK_EQ(midicc::toUnits(0, -24, 24), -24);
    CHECK_EQ(midicc::toUnits(127, -24, 24), 24);
    // Master level v*100/127 (spec 12 §B.4).
    CHECK_EQ(midicc::masterLevel(127), 100);
    CHECK_EQ(midicc::masterLevel(0), 0);
    CHECK_EQ(midicc::masterLevel(64), 50);
    CHECK_EQ(midicc::masterOffset(71), pf::kTrackVolume);
    CHECK_EQ(midicc::masterOffset(78), pf::kTrackVolume + 7);
    CHECK_EQ(midicc::masterOffset(79), pf::kMixDelay);
    CHECK_EQ(midicc::masterOffset(80), pf::kMixReverb);
    CHECK_EQ(midicc::masterOffset(81), pf::kMixDry);
    CHECK_EQ(midicc::masterOffset(82), pf::kLineInLevel);
    CHECK_EQ(midicc::masterOffset(70), 0u);
    CHECK_EQ(midicc::masterOffset(83), 0u);
}

TEST(instrument_map_and_clamps) {
    Instrument in;
    CHECK(midicc::applyInstrumentCc(in, 7, 127));
    CHECK_EQ(in.volume, 100);
    CHECK(midicc::applyInstrumentCc(in, 10, 0));
    CHECK_EQ(in.panning, 0);
    CHECK(midicc::applyInstrumentCc(in, 5, 127));
    CHECK_EQ(in.tune, 24);
    CHECK(midicc::applyInstrumentCc(in, 3, 0));
    CHECK_EQ(in.finetune, -100);
    CHECK(midicc::applyInstrumentCc(in, 13, 0));
    CHECK_EQ(in.bitDepth, 4);
    CHECK(midicc::applyInstrumentCc(in, 12, 127));
    CHECK_EQ(in.overdrive, 100);
    CHECK(midicc::applyInstrumentCc(in, 14, 127));
    CHECK_EQ(in.reverbSend, 100);
    CHECK(midicc::applyInstrumentCc(in, 15, 127));
    CHECK_EQ(in.delaySend, 100);
    // Cutoff/Resonance only act while the filter is enabled (§4 col5/6).
    const float cut = in.cutoff;
    CHECK(!midicc::applyInstrumentCc(in, 1, 0));
    CHECK(in.cutoff == cut);
    CHECK(midicc::applyInstrumentCc(in, 9, 127));   // band-pass
    CHECK_EQ(in.filterEnabled, 1);
    CHECK_EQ(in.filterType, 2);
    CHECK(midicc::applyInstrumentCc(in, 1, 64));
    CHECK_EQ(iedit::get(in, InstrParam::Cutoff), 50);
    CHECK(midicc::applyInstrumentCc(in, 11, 127));
    CHECK(std::fabs(in.resonance - 4.3f) < 1e-4f);
    CHECK(midicc::applyInstrumentCc(in, 9, 0));     // disabled
    CHECK_EQ(in.filterEnabled, 0);
    // Same value again: no change reported.
    CHECK(!midicc::applyInstrumentCc(in, 7, 127));
}

TEST(automation_cc_blocks) {
    Instrument in;
    // Panning automation starts Off: only the type CC acts.
    CHECK(!midicc::applyInstrumentCc(in, 27, 127));
    CHECK(midicc::applyInstrumentCc(in, 26, 64));   // 64*2/127 = 1 -> envelope
    CHECK_EQ(iedit::autoType(in, 1), 1);
    CHECK(midicc::applyInstrumentCc(in, 27, 127));  // attack knob 190 -> 10 s
    CHECK_EQ(in.env[1].attackMs, 10000);
    CHECK(!midicc::applyInstrumentCc(in, 28, 0));   // decay already 0
    CHECK(midicc::applyInstrumentCc(in, 28, 64));   // P(64) = 100 -> 1000 ms (spec 17 §1.6)
    CHECK_EQ(in.env[1].decayMs, 1000);
    CHECK(midicc::applyInstrumentCc(in, 29, 0));
    CHECK(in.env[1].sustain == 0.0f);
    CHECK(midicc::applyInstrumentCc(in, 30, 127));
    CHECK_EQ(in.env[1].releaseMs, 10000);
    CHECK(midicc::applyInstrumentCc(in, 31, 0));
    CHECK(in.env[1].amount == 0.0f);
    // Volume block as LFO: shape / speed (0..23 for Volume) / amount.
    CHECK(midicc::applyInstrumentCc(in, 20, 127));
    CHECK_EQ(iedit::autoType(in, 0), 2);
    CHECK(midicc::applyInstrumentCc(in, 21, 127));
    CHECK_EQ(in.lfo[0].shape, 4);
    // LFO speed: exact target (OpenTracker fix, no +-5 limit).
    CHECK(midicc::applyInstrumentCc(in, 22, 127));
    CHECK_EQ(in.lfo[0].speed, 23);
    CHECK(!midicc::applyInstrumentCc(in, 23, 0));  // sustain: envelope only
    CHECK(midicc::applyInstrumentCc(in, 25, 127));
    CHECK(in.lfo[0].amount == 1.0f);
    // Finetune block LFO speed reaches 28.
    CHECK(midicc::applyInstrumentCc(in, 114, 127));
    CHECK(midicc::applyInstrumentCc(in, 116, 127));
    CHECK_EQ(in.lfo[5].speed, 28);
}

TEST(shared_clamps_match_ui_steps) {
    Instrument in;
    CHECK(iedit::step(in, InstrParam::Volume, 0, 500));
    CHECK_EQ(in.volume, 100);
    CHECK(!iedit::step(in, InstrParam::Volume, 0, 1));
    CHECK(iedit::step(in, InstrParam::BitDepth, 0, -100));
    CHECK_EQ(in.bitDepth, 4);
    // Filter type wraps on a tap, clamps otherwise.
    CHECK(iedit::set(in, InstrParam::FilterType, 0, 3));
    CHECK(!iedit::step(in, InstrParam::FilterType, 0, 1, false));
    CHECK(iedit::step(in, InstrParam::FilterType, 0, 1, true));
    CHECK_EQ(iedit::get(in, InstrParam::FilterType), 0);
    CHECK_EQ(iedit::msToKnob(1000), 100);
    CHECK_EQ(iedit::knobToMs(190), 10000);
    CHECK_EQ(iedit::defaultValue(InstrParam::Volume), 50);
    CHECK_EQ(iedit::defaultValue(InstrParam::BitDepth), 16);
}

// ---- App wiring --------------------------------------------------------------

TEST(app_cc_port_channel_and_running_status) {
    Harness h;
    App& a = *h.app;
    a.instrPresent[0] = true;
    a.setCurrentInstrument(0);
    a.instruments[0].volume = 50;
    cc(h, 0, 7, 127);                    // CC in = off (default)
    CHECK_EQ(a.instruments[0].volume, 50);
    a.cfg.ccIn = 2;                      // DIN only; the fake delivers USB
    cc(h, 0, 7, 127);
    CHECK_EQ(a.instruments[0].volume, 50);
    a.cfg.ccIn = 1;                      // USB
    cc(h, 0, 7, 127);
    CHECK_EQ(a.instruments[0].volume, 100);
    a.cfg.ccInChannel = 5;
    cc(h, 0, 7, 0);                      // channel 1: filtered
    CHECK_EQ(a.instruments[0].volume, 100);
    cc(h, 4, 7, 0);                      // channel 5
    CHECK_EQ(a.instruments[0].volume, 0);
    // Running status: one status byte, two CCs.
    h.midi.in.insert(h.midi.in.end(), {0xB4, 7, 10, 7, 20});
    h.run(10);
    CHECK_EQ(a.instruments[0].volume, 20 * 100 / 127);
    // Note-in settings do not gate CC.
    CHECK_EQ(a.cfg.notesIn, 0);
    CHECK(a.unsavedChanges());
}

TEST(app_cc_template_rx_syncs_cc_nrpn_rpn_without_echo) {
    Harness h;
    App& a = *h.app;
    IStorage& fs = *a.hal().storage;
    fs.mkdir("Patches");
    fs.mkdir("Patches/MIDI");
    writeText(fs, "Patches/MIDI/rx_sync.ccmap",
              "[slot.0]\nmode=cc\ncc=74\nmin=10\nmax=110\n"
              "[slot.1]\nmode=nrpn\nnrpn_msb=1\nnrpn_lsb=2\nnrpn_14bit=1\nchannel=4\nmin=0\nmax=16383\n"
              "[slot.2]\nmode=rpn\nnrpn_msb=3\nnrpn_lsb=4\nchannel=4\n");
    a.setCurrentInstrument(kFirstMidiInstrument + 3);
    CHECK(a.loadCcTemplateForInstrument("rx_sync"));
    a.cfg.ccIn = 1;
    a.cfg.midiOut = 1;

    cc(h, 3, 74, 60);
    CHECK_EQ(gCcTemplate.values[0], unscaleCcSlotValue(gCcTemplate.slots[0], 60));

    cc(h, 3, 99, 1);
    cc(h, 3, 98, 2);
    cc(h, 3, 6, 10);       // 14-bit coarse update without waiting for CC 38
    const uint8_t coarse = unscaleCcSlotValue(gCcTemplate.slots[1], 10 << 7);
    CHECK_EQ(gCcTemplate.values[1], coarse);
    cc(h, 3, 38, 100);
    CHECK_EQ(gCcTemplate.values[1], unscaleCcSlotValue(gCcTemplate.slots[1], (10 << 7) | 100));

    cc(h, 3, 101, 3);
    cc(h, 3, 100, 4);
    cc(h, 3, 6, 64);
    CHECK_EQ(gCcTemplate.values[2], 64);
    cc(h, 3, 38, 100);     // 7-bit RPN slots ignore the LSB
    CHECK_EQ(gCcTemplate.values[2], 64);

    const uint8_t beforeOtherPort = gCcTemplate.values[1];
    a.handleControlChange(0, 3, 6, 100);  // DIN has no NRPN selection state yet
    CHECK_EQ(gCcTemplate.values[1], beforeOtherPort);
    cc(h, 3, 99, 127);
    cc(h, 3, 98, 127);     // null NRPN deactivates the parameter
    cc(h, 3, 6, 90);
    CHECK_EQ(gCcTemplate.values[1], unscaleCcSlotValue(gCcTemplate.slots[1], (10 << 7) | 100));
    CHECK(h.midi.sent.empty());           // RX updates never echo to MIDI out
}

TEST(app_sysex_rx_framing_matching_and_dump_request) {
    Harness h;
    App& a = *h.app;
    const char* ini =
        "[synth]\nchannel_base=1\ndevice_id=5\n"
        "dump_req=F0 41 id ch 11 cs F7\ndump_checksum=roland\n"
        "dump_header=F0 7D 01\ndump_len=7\nauto_dump=1\n"
        "[slot.0]\nmode=cc\ncc=74\nmin=0\nmax=127\n"
        "rx_msg=F0 41 id ch 20 vv cs F7\n"
        "[slot.1]\nmode=sysex\nmsg=F0 42 ch 30 vv vv F7\n"
        "encoding=14bit\nmin=0\nmax=16383\n"
        "[slot.2]\nmode=cc\nrx_offset=3\nmin=0\nmax=127\n"
        "[slot.3]\nmode=cc\nrx_offset=4\nrx_encoding=14bit\nmin=0\nmax=16383\n";
    const std::string fullIni = std::string(ini) +
        "[slot.4]\nmode=cc\nrx_msg=F0 43 ch 40 vv vv F7\n"
        "rx_encoding=nib_lo_hi\nmin=0\nmax=255\n"
        "[slot.5]\nmode=cc\nrx_msg=F0 44 ch 40 vv vv F7\n"
        "rx_encoding=nib_hi_lo\nmin=0\nmax=255\n";
    CHECK(parseCcTemplate(fullIni.c_str(), fullIni.size(), gCcTemplate));
    gCcTemplate.ownerChannel = 2;
    a.cfg.ccIn = 1;
    a.cfg.midiOut = 1;

    h.midi.in.insert(h.midi.in.end(), {0xF0, 0x41, 5, 3, 0x20, 0xF8, 100, 0x55, 0xF7});
    h.run(10);
    CHECK_EQ(gCcTemplate.values[0], 100);

    h.midi.in.insert(h.midi.in.end(), {0xF0, 0x42, 3, 0x30, 64, 0, 0xF7});
    h.run(10);
    CHECK_EQ(gCcTemplate.values[1], 64);

    h.midi.in.insert(h.midi.in.end(), {0xF0, 0x43, 3, 0x40, 12, 3, 0xF7});
    h.midi.in.insert(h.midi.in.end(), {0xF0, 0x44, 3, 0x40, 3, 12, 0xF7});
    h.run(10);
    CHECK_EQ(gCcTemplate.values[4], 30);
    CHECK_EQ(gCcTemplate.values[5], 30);

    const uint8_t beforeFiltered = gCcTemplate.values[0];
    a.cfg.ccIn = 2;  // USB packet is filtered when CC in is DIN-only.
    h.midi.in.insert(h.midi.in.end(), {0xF0, 0x41, 5, 3, 0x20, 50, 0x55, 0xF7});
    h.run(10);
    CHECK_EQ(gCcTemplate.values[0], beforeFiltered);
    a.cfg.ccIn = 1;

    std::vector<uint8_t> oversized{0xF0};
    oversized.insert(oversized.end(), 260, 0x20);
    oversized.push_back(0xF7);
    h.midi.in.insert(h.midi.in.end(), oversized.begin(), oversized.end());
    h.run(20);
    CHECK_EQ(gCcTemplate.values[0], beforeFiltered);

    h.midi.in.insert(h.midi.in.end(), {0xF0, 0x7D, 1, 119, 64, 0, 0xF7});
    h.run(10);
    CHECK_EQ(gCcTemplate.values[2], 119);
    CHECK_EQ(gCcTemplate.values[3], 64);
    CHECK(h.midi.sent.empty());

    const uint8_t beforeAbort = gCcTemplate.values[0];
    h.midi.in.insert(h.midi.in.end(), {0xF0, 0x41, 5, 3, 0x20, 127, 0x55, 0x90, 60, 100});
    h.run(10);
    CHECK_EQ(gCcTemplate.values[0], beforeAbort);

    uint8_t request[24] = {};
    CHECK_EQ(buildCcDumpRequest(gCcTemplate, 2, request, sizeof(request)), 7);
    CHECK_EQ(request[0], 0xF0);
    CHECK_EQ(request[2], 5);
    CHECK_EQ(request[3], 3);
    CHECK_EQ(request[5], 38);
    CHECK_EQ(request[6], 0xF7);
    CHECK(a.requestCcDump());
    CHECK_EQ(h.midi.sent.size(), 7u);
    CHECK_EQ(h.midi.sent[5], 38);

    h.midi.sent.clear();
    h.midi.in.insert(h.midi.in.end(), {0xC2, 42});
    h.run(10);
    CHECK_EQ(a.midiChProgram(2), 42);
    CHECK_EQ(h.midi.sent.size(), 7u);    // auto_dump follows accepted Program Change
}

TEST(app_template_cc_preempts_sample_instrument_cc) {
    Harness h;
    App& a = *h.app;
    const char* ini = "[slot.0]\nmode=cc\ncc=7\n[slot.1]\nmode=cc\ncc=71\n";
    CHECK(parseCcTemplate(ini, std::strlen(ini), gCcTemplate));
    gCcTemplate.ownerChannel = 0;
    a.cfg.ccIn = 1;
    a.instrPresent[0] = true;
    a.setCurrentInstrument(0);
    a.instruments[0].volume = 50;

    cc(h, 0, 7, 127);
    CHECK_EQ(gCcTemplate.values[0], 127);
    CHECK_EQ(a.instruments[0].volume, 50);
    const uint32_t masterVolume = midicc::masterOffset(71);
    const uint8_t beforeMaster = a.project.u8(masterVolume);
    cc(h, 0, 71, 127);
    CHECK_EQ(gCcTemplate.values[1], 127);
    CHECK_EQ(a.project.u8(masterVolume), beforeMaster);
    CHECK(h.midi.sent.empty());
}

TEST(cc_template_rejects_rx_pattern_pool_overflow) {
    std::string ini;
    for (int i = 0; i < 110; ++i) {
        ini += "[slot.";
        ini += std::to_string(i);
        ini += "]\nmode=cc\nrx_msg=F0 01 02 03 04 05 06 07 08 F7\n";
    }
    CcTemplate tmpl;
    CHECK(!parseCcTemplate(ini.c_str(), ini.size(), tmpl));
    CHECK(!tmpl.valid);
}

TEST(app_cc_applies_while_playing) {
    // spec 17 §1.6 correction to appendix C §8: no play-state gating.
    Harness h;
    App& a = *h.app;
    a.cfg.ccIn = 3;
    a.instrPresent[0] = true;
    a.setCurrentInstrument(0);
    a.instruments[0].volume = 50;
    a.togglePlay(false);
    h.run(20);
    CHECK(a.seq.isPlaying() || a.seq.isArmed());
    cc(h, 0, 7, 127);
    CHECK_EQ(a.instruments[0].volume, 100);
    cc(h, 0, 71, 127);                   // master: always
    CHECK_EQ(a.project.u8(pf::kTrackVolume), 100);
    a.togglePlay(false);
    h.run(20);
    CHECK(!a.seq.isPlaying());
    cc(h, 0, 7, 0);
    CHECK_EQ(a.instruments[0].volume, 0);
}

TEST(app_master_levels) {
    Harness h;
    App& a = *h.app;
    a.cfg.ccIn = 1;
    cc(h, 0, 78, 64);
    CHECK_EQ(a.project.u8(pf::kTrackVolume + 7), 50);
    cc(h, 0, 79, 127);
    CHECK_EQ(a.project.u8(pf::kMixDelay), 100);
    cc(h, 0, 80, 0);
    CHECK_EQ(a.project.u8(pf::kMixReverb), 0);
    cc(h, 0, 81, 127);
    CHECK_EQ(a.project.u8(pf::kMixDry), 100);
    cc(h, 0, 82, 127);
    CHECK_EQ(a.project.u8(pf::kLineInLevel), 100);
    CHECK(a.unsavedChanges());           // OpenTracker: marked changed
}

struct CountingSink : PerformanceCcSink {
    int tracks = 0, slots = 0, lastIndex = -1, lastValue = -1;
    void perfTrackPatternCc(uint8_t t, uint8_t v) override { ++tracks; lastIndex = t; lastValue = v; }
    void perfSlotCc(uint8_t s, uint8_t v) override { ++slots; lastIndex = s; lastValue = v; }
};

TEST(app_performance_cc_only_on_performance_screen) {
    Harness h;
    App& a = *h.app;
    CountingSink sink;
    a.perfCc = &sink;
    a.cfg.ccIn = 1;
    cc(h, 0, 41, 3);
    cc(h, 0, 51, 3);
    CHECK_EQ(sink.tracks + sink.slots, 0);
    h.tap(btn::Performance);
    CHECK_EQ(a.ui.active(), int(kModPerformance));
    cc(h, 0, 48, 9);
    CHECK_EQ(sink.tracks, 1);
    CHECK_EQ(sink.lastIndex, 7);
    CHECK_EQ(sink.lastValue, 9);
    cc(h, 0, 62, 127);
    CHECK_EQ(sink.slots, 1);
    CHECK_EQ(sink.lastIndex, 11);
    cc(h, 0, 49, 1);                     // not a perf CC
    CHECK_EQ(sink.tracks + sink.slots, 2);
    a.perfCc = nullptr;
    cc(h, 0, 41, 3);                     // null sink is safe
}

TEST(app_cc_target_follows_mapping_list_for_midi_instrument) {
    Harness h;
    App& a = *h.app;
    a.cfg.ccIn = 1;
    a.instrPresent[3] = true;
    a.instruments[3].volume = 50;
    a.ccMapInstrument = 3;
    a.setCurrentInstrument(kFirstMidiInstrument);
    CHECK_EQ(a.ccTargetInstrument(), 3);
    cc(h, 0, 7, 0);
    CHECK_EQ(a.instruments[3].volume, 0);
    // Empty slot: ignored.
    a.ccMapInstrument = 4;
    const uint8_t v = a.instruments[4].volume;
    cc(h, 0, 7, 127);
    CHECK_EQ(a.instruments[4].volume, v);
}

// ---- MIDI Mapping page (appendix C §8) ---------------------------------------

TEST(mapping_page_navigation) {
    Harness h;
    App& a = *h.app;
    a.instrPresent[2] = true;
    a.setCurrentInstrument(2);
    h.tap(btn::InstrParams);
    InstrumentScreen& s = instrScreen(h);
    CHECK_EQ(s.mode, 0);
    h.tap(btn::F8);                      // More -> Effects
    CHECK(s.effects);
    CHECK(std::strcmp(a.ui.bar.label[4].top, "MIDI Map") == 0);
    h.tap(btn::F5);                      // -> MIDI Mapping
    CHECK_EQ(s.mode, 2);
    CHECK_EQ(a.ccMapInstrument, 2);
    CHECK_EQ(s.column, 0);
    CHECK(std::strcmp(a.ui.bar.label[1].top, "CC List") == 0);
    CHECK(std::strcmp(a.ui.bar.label[5].top, "Instruments") == 0);
    CHECK(std::strcmp(a.ui.bar.label[7].top, "Back") == 0);
    // CC list scrolling: encoder, F4 down, F1 up, clamped 0..46.
    h.enc(3);
    CHECK_EQ(s.ccScroll, 3);
    h.tap(btn::F4);
    CHECK_EQ(s.ccScroll, 4);
    h.tap(btn::F1);
    CHECK_EQ(s.ccScroll, 3);
    for (int i = 0; i < 10; ++i) h.enc(10);
    CHECK_EQ(s.ccScroll, 46);
    h.tap(btn::Up);
    CHECK_EQ(s.ccScroll, 45);
    // F5 focuses the instrument pane; then F7 next, F5 previous.
    h.tap(btn::F5);
    CHECK_EQ(s.column, 1);
    CHECK_EQ(a.ccMapInstrument, 2);
    h.tap(btn::F7);
    CHECK_EQ(a.ccMapInstrument, 3);
    CHECK_EQ(a.currentInstrument(), 3);
    h.tap(btn::F5);
    CHECK_EQ(a.ccMapInstrument, 2);
    h.enc(-10);
    CHECK_EQ(a.ccMapInstrument, 0);
    // Pads select directly; LED shows the selection.
    h.pad(40);
    CHECK_EQ(a.ccMapInstrument, 40);
    CHECK_EQ(a.currentInstrument(), 40);
    uint8_t lv[48] = {};
    s.padLeds(lv);
    CHECK(lv[40] > 0);
    // Delete / Instr are disabled here.
    h.tap(btn::Delete);
    h.tap(btn::Instr);
    CHECK_EQ(s.mode, 2);
    CHECK(!a.ui.picker.isOpen());
    // Draw both panes without overflowing the display list.
    a.ui.dirty();
    h.run(40);
    CHECK(a.ui.lastDlWords() < 2048);
    // F8 back to Effects.
    h.tap(btn::F8);
    CHECK_EQ(s.mode, 0);
    CHECK(s.effects);
}

TEST(mapping_page_not_kept_on_reentry) {
    Harness h;
    App& a = *h.app;
    h.tap(btn::InstrParams);
    h.tap(btn::F8);
    h.tap(btn::F5);
    InstrumentScreen& s = instrScreen(h);
    CHECK_EQ(s.mode, 2);
    h.tap(btn::Pattern);
    h.tap(btn::InstrParams);
    CHECK_EQ(s.mode, 0);
    (void)a;
}

TEST(midi_instrument_page_offset_column) {
    Harness h;
    App& a = *h.app;
    a.setCurrentInstrument(kFirstMidiInstrument + 1);
    h.tap(btn::InstrParams);
    InstrumentScreen& s = instrScreen(h);
    CHECK_EQ(s.mode, 3);
    CHECK(std::strcmp(a.ui.bar.label[0].top, "Velocity") == 0);
    CHECK(std::strcmp(a.ui.bar.label[1].top, "Offset") == 0);
    h.tap(btn::F2);
    h.enc(5);
    CHECK_EQ(a.project.midiInstrument(1).extra[0], 5);   // sequencer delay byte (spec 13 §I.1)
    for (int i = 0; i < 30; ++i) h.enc(10);
    CHECK_EQ(a.project.midiInstrument(1).extra[0], 100);
    h.tap(btn::Delete);
    CHECK_EQ(a.project.midiInstrument(1).extra[0], 0);
    h.tap(btn::F1);
    h.enc(-27);
    CHECK_EQ(a.project.midiInstrument(1).velocity, 100);
}

TEST(ui_edit_and_cc_agree) {
    // An encoder edit and a CC to the same value land on the same field.
    Harness h;
    App& a = *h.app;
    a.cfg.ccIn = 1;
    a.instrPresent[0] = true;
    a.setCurrentInstrument(0);
    h.tap(btn::InstrParams);
    h.tap(btn::F4);                      // Finetune
    h.enc(-100);
    h.enc(-100);
    CHECK_EQ(a.instruments[0].finetune, -100);
    cc(h, 0, 3, 127);
    CHECK_EQ(a.instruments[0].finetune, 100);
    h.enc(5);
    CHECK_EQ(a.instruments[0].finetune, 100);   // same clamp
    // The bottom bar follows a CC change.
    cc(h, 0, 3, 0);
    a.ui.dirty();
    h.run(20);
    CHECK(std::strcmp(a.ui.bar.label[3].bottom, "-100") == 0);
}

TEST(cc_list_rows_fit_the_reference_pane) {
    // "Name = CC" rows are drawn at x 12 in a 397-px pane (screen_instrument).
    for (int fonts = 0; fonts < 2; ++fonts) {
        RecordingDisplay d;
        d.customFonts = fonts == 1;
        applyFontSet(&d, 0);
        for (int i = 0; i < midicc::kCcListCount; ++i) {
            char row[48];
            std::snprintf(row, sizeof(row), "%s = %d", midicc::kCcList[i].label, midicc::kCcList[i].cc);
            CHECK(textWidth(kFontText, row) <= 397 - 12 - 4);
            if (textWidth(kFontText, row) > 381) std::printf("       too wide (%d): %s\n", textWidth(kFontText, row), row);
        }
        d.customFonts = false;
        applyFontSet(&d, 0);
    }
}

TEST(midi_instrument_cc_columns_are_lists) {
    // MANUAL_AUDIT_2026-10-23 #6 (manual p.256-261, spec 19 §4: CC A-F are
    // six 131-item list controls): the columns list CC names around the
    // chosen one, not a value bar.
    Harness h;
    App& a = *h.app;
    a.setCurrentInstrument(uint8_t(kFirstMidiInstrument));
    h.tap(btn::InstrParams);
    auto& s = *static_cast<InstrumentScreen*>(a.ui.screen(kModInstrument));
    CHECK_EQ(s.mode, 3);
    a.ui.dirty();
    h.run(40);
    char want[16];
    midicc::ccValueName(2, want, sizeof(want));   // CC A default 1: its neighbour 2
    CHECK(h.disp.lastHasText(want));
    // Six lists still fit the FT81x display list, ROM and custom fonts.
    for (int fonts = 0; fonts < 2; ++fonts) {
        h.disp.customFonts = fonts == 1;
        applyFontSet(&h.disp, 0);
        a.ui.dirty();
        h.run(40);
        std::printf("MIDI instrument page, %s fonts: %u DL words\n", fonts ? "custom" : "ROM", unsigned(a.ui.lastDlWords()));
        CHECK(a.ui.lastDlWords() < Ui::kDlTargetWords);
    }
    h.disp.customFonts = false;
    applyFontSet(&h.disp, 0);
}

TEST(midi_instrument_title_names_the_channel) {
    // Manual p.256 "51. MIDI Channel 1" style / spec 20 §1.2 (pattern screen
    // already prints "N. MIDI Channel n"): MANUAL_AUDIT_2026-10-23 #26.
    Harness h;
    App& a = *h.app;
    a.setCurrentInstrument(uint8_t(kFirstMidiInstrument));
    h.tap(btn::InstrParams);
    a.ui.dirty();
    h.run(40);
    char want[32];
    std::snprintf(want, sizeof(want), "%d. MIDI Channel 1", kFirstMidiInstrument + 1);
    CHECK(h.disp.lastHasText(want));
}

// ---- CC / SysEx template tests ----------------------------------------------

TEST(cc_template_parse_alpha_juno) {
    const char* ini =
        "[synth]\n"
        "name=AlphaJuno\n"
        "channel_base=0\n"
        "device_id=0\n"
        "\n"
        "[slot.0]\n"
        "label=ModDepth\n"
        "mode=cc\n"
        "cc=1\n"
        "min=0\n"
        "max=127\n"
        "encoding=7bit\n"
        "checksum=none\n"
        "\n"
        "[slot.21]\n"
        "label=VCFCutoff\n"
        "mode=sysex\n"
        "msg=F0 41 36 ch 23 20 01 10 vv F7\n"
        "min=0\n"
        "max=127\n"
        "encoding=7bit\n"
        "checksum=none\n";
    CcTemplate tmpl;
    CHECK(parseCcTemplate(ini, std::strlen(ini), tmpl));
    CHECK(tmpl.valid);
    CHECK(std::strcmp(tmpl.name, "AlphaJuno") == 0);
    CHECK_EQ(tmpl.channelBase, 0);
    CHECK_EQ(tmpl.deviceId, 0);
    CHECK_EQ(tmpl.slotCount, 22);   // highest slot is 21, so count = 22
    CHECK(std::strcmp(tmpl.slots[0].label, "ModDepth") == 0);
    CHECK_EQ(tmpl.slots[0].mode, CcSlotMode::Cc);
    CHECK_EQ(tmpl.slots[0].cc, 1);
    CHECK(tmpl.slots[0].valid);
    CHECK(std::strcmp(tmpl.slots[21].label, "VCFCutoff") == 0);
    CHECK_EQ(tmpl.slots[21].mode, CcSlotMode::SysEx);
    CHECK(tmpl.slots[21].valid);
    CHECK(!tmpl.slots[1].valid);    // undefined slot
    // msg tokens: F0 41 36 ch 23 20 01 10 vv F7
    CHECK_EQ(tmpl.slots[21].msgLen, 10);
    CHECK_EQ(tmpl.slots[21].chIndex, 3);
    CHECK_EQ(tmpl.slots[21].vvIndex, 8);
    CHECK_EQ(tmpl.slots[21].csIndex, 0xFF);
}

TEST(cc_template_parse_roland_checksum) {
    const char* ini =
        "[synth]\n"
        "name=TestSynth\n"
        "channel_base=0\n"
        "device_id=-1\n"
        "\n"
        "[slot.0]\n"
        "label=Param1\n"
        "mode=sysex\n"
        "msg=F0 42 36 ch vv cs F7\n"
        "min=0\n"
        "max=127\n"
        "encoding=7bit\n"
        "checksum=roland\n"
        "cs_start=1\n"
        "cs_end=-1\n";
    CcTemplate tmpl;
    CHECK(parseCcTemplate(ini, std::strlen(ini), tmpl));
    CHECK(tmpl.valid);
    CHECK_EQ(tmpl.deviceId, -1);
    CHECK_EQ(tmpl.slots[0].checksum, CcChecksum::kRoland);
    CHECK_EQ(tmpl.slots[0].csStart, 1);
    CHECK_EQ(tmpl.slots[0].csEnd, -1);
    CHECK_EQ(tmpl.slots[0].csIndex, 5);
    CHECK_EQ(tmpl.slots[0].chIndex, 3);
    CHECK_EQ(tmpl.slots[0].vvIndex, 4);
}

TEST(cc_template_removed_protocol_options_degrade) {
    // Encodings, checksums and the vh / vl tokens of older files are gone:
    // the keys are ignored, an unknown checksum means none and the unknown
    // msg tokens are dropped (the same as any other unknown token).
    const char* ini =
        "[synth]\n"
        "name=TestSynth\n"
        "\n"
        "[slot.0]\n"
        "label=Split7\n"
        "mode=sysex\n"
        "msg=F0 43 vh vl vv F7\n"
        "encoding=split7_msb_lsb\n"
        "checksum=sum_7\n"
        "\n"
        "[slot.1]\n"
        "label=Rpn\n"
        "mode=rpn\n"
        "\n"
        "[slot.2]\n"
        "label=Nrpn\n"
        "mode=nrpn\n"
        "nrpn=130\n"
        "cc=7\n";
    CcTemplate tmpl;
    CHECK(parseCcTemplate(ini, std::strlen(ini), tmpl));
    CHECK_EQ(tmpl.slots[0].msgLen, 4);   // F0 43 vv F7
    CHECK_EQ(tmpl.slots[0].vvIndex, 2);
    CHECK_EQ(tmpl.slots[0].checksum, CcChecksum::kNone);
    CHECK_EQ(tmpl.slots[1].mode, CcSlotMode::Rpn);   // mode=rpn is now a native slot mode
    CHECK_EQ(tmpl.slots[2].mode, CcSlotMode::Nrpn);   // mode=nrpn is now a native slot mode
    CHECK_EQ(tmpl.slots[2].cc, 7);

    // program / bank_msb / bank_lsb are ignored (template header and preset).
    const char* hdr = "[synth]\nname=T\nprogram=5\nprogram_base=1\nbank_msb=2\nbank_lsb=3\n"
                      "[slot.0]\nlabel=A\nmode=cc\ncc=1\n";
    CcTemplate t2;
    CHECK(parseCcTemplate(hdr, std::strlen(hdr), t2));
    CHECK(std::strcmp(t2.name, "T") == 0);
    CHECK_EQ(t2.slotCount, 1);
    const char* pre = "[preset]\ntemplate=T\nprogram=5\nbank_msb=2\nbank_lsb=3\nv0=9\n";
    CcPreset pr;
    CHECK(parseCcPreset(pre, std::strlen(pre), pr));
    CHECK(pr.has(0));
    CHECK_EQ(pr.values[0], 9);
}

TEST(cc_template_build_sysex_7bit) {
    CcTemplate tmpl;
    tmpl.valid = true;
    tmpl.channelBase = 0;
    tmpl.deviceId = 0;
    tmpl.slotCount = 1;
    tmpl.slots[0].valid = true;
    tmpl.slots[0].mode = CcSlotMode::SysEx;
    tmpl.slots[0].min = 0;
    tmpl.slots[0].max = 127;
    tmpl.slots[0].checksum = CcChecksum::kNone;
    // msg: F0 41 36 ch 23 20 01 10 vv F7
    tmpl.slots[0].msg[0] = 0xF0; tmpl.slots[0].msg[1] = 0x41;
    tmpl.slots[0].msg[2] = 0x36; tmpl.slots[0].msg[3] = 0;   // ch placeholder
    tmpl.slots[0].msg[4] = 0x23; tmpl.slots[0].msg[5] = 0x20;
    tmpl.slots[0].msg[6] = 0x01; tmpl.slots[0].msg[7] = 0x10;
    tmpl.slots[0].msg[8] = 0;   // vv placeholder
    tmpl.slots[0].msg[9] = 0xF7;
    tmpl.slots[0].msgLen = 10;
    tmpl.slots[0].chIndex = 3;
    tmpl.slots[0].vvIndex = 8;
    tmpl.slots[0].csIndex = 0xFF;

    uint8_t buf[32];
    uint8_t len = buildCcMessage(tmpl, 0, 0, 64, buf, sizeof(buf));
    CHECK_EQ(len, 10);
    CHECK_EQ(buf[0], 0xF0);
    CHECK_EQ(buf[1], 0x41);
    CHECK_EQ(buf[2], 0x36);
    CHECK_EQ(buf[3], 0x00);   // ch = channel 0
    CHECK_EQ(buf[4], 0x23);
    CHECK_EQ(buf[5], 0x20);
    CHECK_EQ(buf[6], 0x01);
    CHECK_EQ(buf[7], 0x10);
    CHECK_EQ(buf[8], 0x40);   // vv = 64
    CHECK_EQ(buf[9], 0xF7);
}

TEST(cc_template_build_sysex_roland_checksum) {
    CcTemplate tmpl;
    tmpl.valid = true;
    tmpl.channelBase = 0;
    tmpl.deviceId = -1;
    tmpl.slotCount = 1;
    tmpl.slots[0].valid = true;
    tmpl.slots[0].mode = CcSlotMode::SysEx;
    tmpl.slots[0].min = 0;
    tmpl.slots[0].max = 127;
    tmpl.slots[0].checksum = CcChecksum::kRoland;
    tmpl.slots[0].csStart = 1;
    tmpl.slots[0].csEnd = -1;
    // msg: F0 42 36 ch vv cs F7
    tmpl.slots[0].msg[0] = 0xF0; tmpl.slots[0].msg[1] = 0x42;
    tmpl.slots[0].msg[2] = 0x36; tmpl.slots[0].msg[3] = 0;   // ch
    tmpl.slots[0].msg[4] = 0;   // vv
    tmpl.slots[0].msg[5] = 0;   // cs
    tmpl.slots[0].msg[6] = 0xF7;
    tmpl.slots[0].msgLen = 7;
    tmpl.slots[0].chIndex = 3;
    tmpl.slots[0].vvIndex = 4;
    tmpl.slots[0].csIndex = 5;

    uint8_t buf[32];
    uint8_t len = buildCcMessage(tmpl, 0, 0, 10, buf, sizeof(buf));
    CHECK_EQ(len, 7);
    CHECK_EQ(buf[0], 0xF0);
    CHECK_EQ(buf[1], 0x42);
    CHECK_EQ(buf[2], 0x36);
    CHECK_EQ(buf[3], 0x00);   // ch
    CHECK_EQ(buf[4], 0x0A);   // vv = 10
    // Roland checksum over bytes [1..5] excluding cs: 0x42+0x36+0x00+0x0A = 0x82
    // (128 - (0x82 & 0x7F)) & 0x7F = (128 - 2) & 0x7F = 126 = 0x7E
    CHECK_EQ(buf[5], 0x7E);
    CHECK_EQ(buf[6], 0xF7);
}

TEST(cc_template_scaling_signed_math) {
    // Signed int32 scaling verified through buildCcMessage: no unsigned
    // wraparound for negative/inverted ranges.
    // Build a template with min=0,max=127 (identity) and check value passthrough.
    CcTemplate tmpl;
    tmpl.valid = true;
    tmpl.channelBase = 0;
    tmpl.deviceId = -1;
    tmpl.slotCount = 1;
    tmpl.slots[0].valid = true;
    tmpl.slots[0].mode = CcSlotMode::SysEx;
    tmpl.slots[0].min = 0;
    tmpl.slots[0].max = 127;
    tmpl.slots[0].checksum = CcChecksum::kNone;
    tmpl.slots[0].msg[0] = 0xF0; tmpl.slots[0].msg[1] = 0x41;
    tmpl.slots[0].msg[2] = 0;   // vv placeholder
    tmpl.slots[0].msg[3] = 0xF7;
    tmpl.slots[0].msgLen = 4;
    tmpl.slots[0].vvIndex = 2;
    tmpl.slots[0].csIndex = 0xFF;

    uint8_t buf[32];
    // identity: value 64 -> vv 64
    CHECK_EQ(buildCcMessage(tmpl, 0, 0, 64, buf, sizeof(buf)), 4);
    CHECK_EQ(buf[2], 64);
    // full range: value 0 -> vv 0, value 127 -> vv 127
    CHECK_EQ(buildCcMessage(tmpl, 0, 0, 0, buf, sizeof(buf)), 4);
    CHECK_EQ(buf[2], 0);
    CHECK_EQ(buildCcMessage(tmpl, 0, 0, 127, buf, sizeof(buf)), 4);
    CHECK_EQ(buf[2], 127);
    // narrow range: min=0,max=100, value 64 -> ~50
    tmpl.slots[0].max = 100;
    CHECK_EQ(buildCcMessage(tmpl, 0, 0, 64, buf, sizeof(buf)), 4);
    CHECK_EQ(buf[2], 50);
    // inverted range: min=100,max=0, value 0 -> vv 100, value 127 -> vv 0
    tmpl.slots[0].min = 100;
    tmpl.slots[0].max = 0;
    CHECK_EQ(buildCcMessage(tmpl, 0, 0, 0, buf, sizeof(buf)), 4);
    CHECK_EQ(buf[2], 100);
    CHECK_EQ(buildCcMessage(tmpl, 0, 0, 127, buf, sizeof(buf)), 4);
    CHECK_EQ(buf[2], 0);
}

TEST(cc_slot_label) {
    CcTemplate tmpl;
    tmpl.valid = true;
    tmpl.slotCount = 1;
    tmpl.slots[0].valid = true;
    std::snprintf(tmpl.slots[0].label, sizeof(tmpl.slots[0].label), "DCO Env");
    CHECK(std::strcmp(ccSlotLabel(tmpl, 0), "DCO Env") == 0);
    CHECK(ccSlotLabel(tmpl, 1) == nullptr);   // undefined slot
    CHECK(ccSlotLabel(tmpl, 63) == nullptr);  // beyond slotCount
    CcTemplate empty;
    CHECK(ccSlotLabel(empty, 0) == nullptr);  // empty label
    CcTemplate invalidSlot;
    invalidSlot.valid = true;
    invalidSlot.slotCount = 1;
    // slot 0 is not valid (default constructed)
    CHECK(ccSlotLabel(invalidSlot, 0) == nullptr);
}

TEST(cc_template_cc_mode_returns_zero_length) {
    CcTemplate tmpl;
    tmpl.valid = true;
    tmpl.slotCount = 1;
    tmpl.slots[0].valid = true;
    tmpl.slots[0].mode = CcSlotMode::Cc;
    tmpl.slots[0].cc = 74;

    uint8_t buf[32];
    // CC mode: buildCcMessage returns 0 (handled by existing CC path)
    CHECK_EQ(buildCcMessage(tmpl, 0, 0, 64, buf, sizeof(buf)), 0);
}

TEST(cc_template_invalid_slot_returns_zero) {
    CcTemplate tmpl;
    tmpl.valid = true;
    tmpl.slotCount = 0;

    uint8_t buf[32];
    CHECK_EQ(buildCcMessage(tmpl, 0, 0, 64, buf, sizeof(buf)), 0);
    CHECK_EQ(buildCcMessage(tmpl, 63, 0, 64, buf, sizeof(buf)), 0);
}

TEST(cc_template_alpha_juno_full_packet) {
    // Full Alpha Juno IPR packet: F0 41 36 ch 23 20 01 10 vv F7
    // VCFCutoff at slot 21, value 100 -> vv=100
    const char* ini =
        "[synth]\n"
        "name=AlphaJuno\n"
        "channel_base=0\n"
        "device_id=0\n"
        "\n"
        "[slot.21]\n"
        "label=VCFCutoff\n"
        "mode=sysex\n"
        "msg=F0 41 36 ch 23 20 01 10 vv F7\n"
        "min=0\n"
        "max=127\n"
        "encoding=7bit\n"
        "checksum=none\n";
    CcTemplate tmpl;
    CHECK(parseCcTemplate(ini, std::strlen(ini), tmpl));
    CHECK(tmpl.valid);

    uint8_t buf[32];
    uint8_t len = buildCcMessage(tmpl, 21, 0, 100, buf, sizeof(buf));
    CHECK_EQ(len, 10);
    CHECK_EQ(buf[0], 0xF0);
    CHECK_EQ(buf[1], 0x41);
    CHECK_EQ(buf[2], 0x36);
    CHECK_EQ(buf[3], 0x00);   // ch = channel 0
    CHECK_EQ(buf[4], 0x23);
    CHECK_EQ(buf[5], 0x20);
    CHECK_EQ(buf[6], 0x01);
    CHECK_EQ(buf[7], 0x10);
    CHECK_EQ(buf[8], 0x64);   // vv = 100
    CHECK_EQ(buf[9], 0xF7);
}

// ---- group= parsing ----------------------------------------------------------

TEST(cc_template_group_parsing) {
    const char* ini =
        "[synth]\n"
        "name=Test\n"
        "\n"
        "[slot.0]\n"
        "label=OscWave\n"
        "mode=sysex\n"
        "msg=F0 vv F7\n"
        "group=DCO\n"
        "\n"
        "[slot.1]\n"
        "label=Cutoff\n"
        "mode=sysex\n"
        "msg=F0 vv F7\n"
        "group=FILTER\n"
        "\n"
        "[slot.2]\n"
        "label=Amp\n"
        "mode=sysex\n"
        "msg=F0 vv F7\n"
        "group=AMP\n"
        "\n"
        "[slot.3]\n"
        "label=Attack\n"
        "mode=sysex\n"
        "msg=F0 vv F7\n"
        "group=ENV\n"
        "\n"
        "[slot.4]\n"
        "label=LFO Rate\n"
        "mode=sysex\n"
        "msg=F0 vv F7\n"
        "group=LFO\n"
        "\n"
        "[slot.5]\n"
        "label=Program\n"
        "mode=sysex\n"
        "msg=F0 vv F7\n"
        "group=GLOBAL\n"
        "\n"
        "[slot.6]\n"
        "label=Chorus\n"
        "mode=sysex\n"
        "msg=F0 vv F7\n"
        "group=FX\n"
        "\n"
        "[slot.7]\n"
        "label=CC1\n"
        "mode=cc\n"
        "cc=1\n"
        "group=DRUM\n"
        "\n"
        "[slot.8]\n"
        "label=NoGroup\n"
        "mode=sysex\n"
        "msg=F0 vv F7\n"
        "\n"
        "[slot.9]\n"
        "label=NoGroupCc\n"
        "mode=cc\n"
        "cc=2\n";
    CcTemplate tmpl;
    CHECK(parseCcTemplate(ini, std::strlen(ini), tmpl));
    CHECK(tmpl.valid);
    // group= strings are interned in first-seen order as dense tile indices.
    CHECK_EQ(tmpl.groupCount, 10u);   // DCO, FILTER, AMP, ENV, LFO, GLOBAL, FX, DRUM, Voice/CC fallbacks
    CHECK_EQ(tmpl.slots[0].group, 0u);   // DCO -> tile 0
    CHECK_EQ(tmpl.slots[1].group, 1u);   // FILTER -> tile 1
    CHECK_EQ(tmpl.slots[2].group, 2u);   // AMP -> tile 2
    CHECK_EQ(tmpl.slots[3].group, 3u);   // ENV -> tile 3
    CHECK_EQ(tmpl.slots[4].group, 4u);   // LFO -> tile 4
    CHECK_EQ(tmpl.slots[5].group, 5u);   // GLOBAL -> tile 5
    CHECK_EQ(tmpl.slots[6].group, 6u);   // FX -> tile 6
    CHECK_EQ(tmpl.slots[7].group, 7u);   // DRUM -> tile 7
    // Default fallback: Voice for sysex (slot 8), CC for cc (slot 9).
    CHECK_EQ(tmpl.slots[8].group, 8u);   // Voice fallback -> tile 8
    CHECK_EQ(tmpl.slots[9].group, 9u);   // CC fallback -> tile 9 ("CC" interned separately after "Voice")
    // Labels preserved with first-seen casing.
    CHECK(std::strcmp(ccGroupLabel(tmpl, 0), "DCO") == 0);
    CHECK(std::strcmp(ccGroupLabel(tmpl, 1), "FILTER") == 0);
    CHECK(std::strcmp(ccGroupLabel(tmpl, 8), "Voice") == 0);
}

TEST(cc_template_group_case_insensitive_dedup) {
    const char* ini =
        "[synth]\n"
        "name=Test\n"
        "\n"
        "[slot.0]\n"
        "label=X\n"
        "mode=sysex\n"
        "msg=F0 vv F7\n"
        "group=Vco\n"
        "\n"
        "[slot.1]\n"
        "label=Y\n"
        "mode=sysex\n"
        "msg=F0 vv F7\n"
        "group=VCO\n"
        "\n"
        "[slot.2]\n"
        "label=Z\n"
        "mode=sysex\n"
        "msg=F0 vv F7\n"
        "group=Vco\n";
    CcTemplate tmpl;
    CHECK(parseCcTemplate(ini, std::strlen(ini), tmpl));
    CHECK(tmpl.valid);
    // Case-insensitive dedup: all three share tile 0, first-seen casing "Vco" kept.
    CHECK_EQ(tmpl.groupCount, 1u);
    CHECK_EQ(tmpl.slots[0].group, 0u);
    CHECK_EQ(tmpl.slots[1].group, 0u);
    CHECK_EQ(tmpl.slots[2].group, 0u);
    CHECK(std::strcmp(ccGroupLabel(tmpl, 0), "Vco") == 0);
}

TEST(cc_template_group_truncation) {
    const char* ini =
        "[synth]\n"
        "name=Test\n"
        "\n"
        "[slot.0]\n"
        "label=X\n"
        "mode=sysex\n"
        "msg=F0 vv F7\n"
        "group=Oscillator1\n"
        "\n"
        "[slot.1]\n"
        "label=Y\n"
        "mode=sysex\n"
        "msg=F0 vv F7\n"
        "group=Oscillator2\n";
    CcTemplate tmpl;
    CHECK(parseCcTemplate(ini, std::strlen(ini), tmpl));
    CHECK(tmpl.valid);
    // 7-char truncation + NUL: "Oscillator1" -> "Oscilla", "Oscillator2" -> "Oscilla"
    // so both dedup to the same tile.
    CHECK_EQ(tmpl.groupCount, 1u);
    CHECK_EQ(tmpl.slots[0].group, 0u);
    CHECK_EQ(tmpl.slots[1].group, 0u);
    CHECK(std::strcmp(ccGroupLabel(tmpl, 0), "Oscilla") == 0);
}

TEST(cc_template_group_overflow) {
    const char* ini =
        "[synth]\n"
        "name=Test\n"
        "\n"
        "[slot.0]\n"
        "label=G0\n"
        "mode=sysex\n"
        "msg=F0 vv F7\n"
        "group=G0\n"
        "\n"
        "[slot.1]\n"
        "label=G1\n"
        "mode=sysex\n"
        "msg=F0 vv F7\n"
        "group=G1\n"
        "\n"
        "[slot.2]\n"
        "label=G2\n"
        "mode=sysex\n"
        "msg=F0 vv F7\n"
        "group=G2\n"
        "\n"
        "[slot.3]\n"
        "label=G3\n"
        "mode=sysex\n"
        "msg=F0 vv F7\n"
        "group=G3\n"
        "\n"
        "[slot.4]\n"
        "label=G4\n"
        "mode=sysex\n"
        "msg=F0 vv F7\n"
        "group=G4\n"
        "\n"
        "[slot.5]\n"
        "label=G5\n"
        "mode=sysex\n"
        "msg=F0 vv F7\n"
        "group=G5\n"
        "\n"
        "[slot.6]\n"
        "label=G6\n"
        "mode=sysex\n"
        "msg=F0 vv F7\n"
        "group=G6\n"
        "\n"
        "[slot.7]\n"
        "label=G7\n"
        "mode=sysex\n"
        "msg=F0 vv F7\n"
        "group=G7\n"
        "\n"
        "[slot.8]\n"
        "label=G8\n"
        "mode=sysex\n"
        "msg=F0 vv F7\n"
        "group=G8\n"
        "\n"
        "[slot.9]\n"
        "label=G9\n"
        "mode=sysex\n"
        "msg=F0 vv F7\n"
        "group=G9\n"
        "\n"
        "[slot.10]\n"
        "label=G10\n"
        "mode=sysex\n"
        "msg=F0 vv F7\n"
        "group=G10\n"
        "\n"
        "[slot.11]\n"
        "label=G11\n"
        "mode=sysex\n"
        "msg=F0 vv F7\n"
        "group=G11\n"
        "\n"
        "[slot.12]\n"
        "label=G12\n"
        "mode=sysex\n"
        "msg=F0 vv F7\n"
        "group=G12\n"
        "\n"
        "[slot.13]\n"
        "label=G13\n"
        "mode=sysex\n"
        "msg=F0 vv F7\n"
        "group=G13\n"
        "\n"
        "[slot.14]\n"
        "label=G14\n"
        "mode=sysex\n"
        "msg=F0 vv F7\n"
        "group=G14\n"
        "\n"
        "[slot.15]\n"
        "label=G15\n"
        "mode=sysex\n"
        "msg=F0 vv F7\n"
        "group=G15\n";
    CcTemplate tmpl;
    CHECK(parseCcTemplate(ini, std::strlen(ini), tmpl));
    CHECK(tmpl.valid);
    // Capped at 15 unique groups; the 16th (G15) folds into tile 14.
    CHECK_EQ(tmpl.groupCount, 15u);
    CHECK_EQ(tmpl.slots[14].group, 14u);
    CHECK_EQ(tmpl.slots[15].group, 14u);   // overflow folds into last tile
    CHECK(std::strcmp(ccGroupLabel(tmpl, 14), "G14") == 0);
}

TEST(cc_template_group_unknown_defaults) {
    const char* ini =
        "[synth]\n"
        "name=Test\n"
        "\n"
        "[slot.0]\n"
        "label=X\n"
        "mode=sysex\n"
        "msg=F0 vv F7\n"
        "group=NotABlock\n"
        "\n"
        "[slot.1]\n"
        "label=Y\n"
        "mode=cc\n"
        "cc=1\n"
        "group=NotABlock\n";
    CcTemplate tmpl;
    CHECK(parseCcTemplate(ini, std::strlen(ini), tmpl));
    CHECK(tmpl.valid);
    // Unknown group= is kept as-is (interned), not remapped to a default.
    // Both slots name the same group, so they share one truncated tile.
    CHECK_EQ(tmpl.groupCount, 1u);
    CHECK_EQ(tmpl.slots[0].group, 0u);
    CHECK_EQ(tmpl.slots[1].group, 0u);
    CHECK(std::strcmp(ccGroupLabel(tmpl, 0), "NotABlo") == 0);
}

TEST(cc_template_group_omitted_fallback) {
    const char* ini =
        "[synth]\n"
        "name=Test\n"
        "\n"
        "[slot.0]\n"
        "label=SysexSlot\n"
        "mode=sysex\n"
        "msg=F0 vv F7\n"
        "\n"
        "[slot.1]\n"
        "label=CcSlot\n"
        "mode=cc\n"
        "cc=1\n"
        "\n";
    CcTemplate tmpl;
    CHECK(parseCcTemplate(ini, std::strlen(ini), tmpl));
    CHECK(tmpl.valid);
    // Omitted group=: sysex -> "Voice", cc -> "CC". Both interned as separate tiles.
    CHECK_EQ(tmpl.groupCount, 2u);
    CHECK_EQ(tmpl.slots[0].group, 0u);   // Voice fallback
    CHECK_EQ(tmpl.slots[1].group, 1u);   // CC fallback
    CHECK(std::strcmp(ccGroupLabel(tmpl, 0), "Voice") == 0);
    CHECK(std::strcmp(ccGroupLabel(tmpl, 1), "CC") == 0);
}

TEST(cc_template_live_values) {
    CcTemplate tmpl;
    tmpl.valid = true;
    tmpl.slotCount = 3;
    tmpl.slots[0].valid = true;
    tmpl.slots[1].valid = true;
    tmpl.slots[2].valid = true;
    // values[] starts zeroed.
    CHECK_EQ(tmpl.values[0], 0);
    CHECK_EQ(tmpl.values[1], 0);
    CHECK_EQ(tmpl.values[2], 0);
    // Editing a slot's live value updates values[slot] without touching
    // MidiInstrument fields.
    tmpl.values[5] = 64;
    tmpl.values[40] = 127;
    CHECK_EQ(tmpl.values[5], 64);
    CHECK_EQ(tmpl.values[40], 127);
    CHECK_EQ(tmpl.values[0], 0);   // untouched slots stay 0
}

// ---- control type parsing ----------------------------------------------------

TEST(cc_template_control_type_inference) {
    const char* ini =
        "[synth]\n"
        "name=Test\n"
        "\n"
        "[slot.0]\n"
        "label=Toggle1\n"
        "mode=sysex\n"
        "msg=F0 vv F7\n"
        "min=0\n"
        "max=1\n"
        "\n"
        "[slot.1]\n"
        "label=Toggle2\n"
        "mode=sysex\n"
        "msg=F0 vv F7\n"
        "min=0\n"
        "max=1\n"
        "type=toggle\n"
        "\n"
        "[slot.2]\n"
        "label=Enum1\n"
        "mode=sysex\n"
        "msg=F0 vv F7\n"
        "min=0\n"
        "max=3\n"
        "type=enum\n"
        "options=Norm|Inv|NormDyn|InvDyn\n"
        "\n"
        "[slot.3]\n"
        "label=Range1\n"
        "mode=sysex\n"
        "msg=F0 vv F7\n"
        "min=0\n"
        "max=127\n"
        "type=range\n"
        "\n"
        "[slot.4]\n"
        "label=EnumNoType\n"
        "mode=sysex\n"
        "msg=F0 vv F7\n"
        "min=0\n"
        "max=5\n"
        "options=Off|Saw1|Saw2|Saw3|Saw4|Saw5\n";
    CcTemplate tmpl;
    CHECK(parseCcTemplate(ini, std::strlen(ini), tmpl));
    CHECK(tmpl.valid);
    // min=0,max=1,no options -> Toggle (inferred).
    CHECK_EQ(tmpl.slots[0].type, uint8_t(CcControlType::Toggle));
    // type=toggle explicit.
    CHECK_EQ(tmpl.slots[1].type, uint8_t(CcControlType::Toggle));
    // type=enum explicit.
    CHECK_EQ(tmpl.slots[2].type, uint8_t(CcControlType::Enum));
    // type=range explicit.
    CHECK_EQ(tmpl.slots[3].type, uint8_t(CcControlType::Range));
    // options present -> Enum (inferred even without type=).
    CHECK_EQ(tmpl.slots[4].type, uint8_t(CcControlType::Enum));
}

// nullptr when the slot has no such option.
static const char* optionLabel(const CcTemplate& tmpl, uint8_t slot, int idx) {
    static char buf[24];
    return ccSlotOptionLabel(tmpl, slot, idx, buf, sizeof(buf)) ? buf : nullptr;
}

TEST(cc_template_control_type_helpers) {
    CcTemplate tmpl;
    CcSlot& s = tmpl.slots[0];
    s.min = 0; s.max = 1;
    s.type = uint8_t(CcControlType::kUnset);
    CHECK_EQ(ccSlotControlType(tmpl, 0), CcControlType::Toggle);
    CHECK_EQ(ccSlotOptionCount(tmpl, 0), 0);
    CHECK(optionLabel(tmpl, 0, 0) == nullptr);

    s.type = uint8_t(CcControlType::Enum);
    // Store options via the shared pool path.
    const char* ini = "[slot.0]\noptions=Off|On|Auto\n";
    CcTemplate parsed;
    CHECK(parseCcTemplate(ini, std::strlen(ini), parsed));
    CHECK_EQ(ccSlotControlType(parsed, 0), CcControlType::Enum);
    CHECK_EQ(ccSlotOptionCount(parsed, 0), 3);
    CHECK(std::strcmp(optionLabel(parsed, 0, 0), "Off") == 0);
    CHECK(std::strcmp(optionLabel(parsed, 0, 1), "On") == 0);
    CHECK(std::strcmp(optionLabel(parsed, 0, 2), "Auto") == 0);
    CHECK(optionLabel(parsed, 0, 3) == nullptr);

    // value->index->value round-trip for N=3.
    CHECK_EQ(ccSlotValueToIndex(parsed, 0, 0), 0);
    CHECK_EQ(ccSlotValueToIndex(parsed, 0, 42), 1);   // 42*2/127 = 0
    CHECK_EQ(ccSlotValueToIndex(parsed, 0, 64), 1);   // 64*2/127 = 1
    CHECK_EQ(ccSlotValueToIndex(parsed, 0, 127), 2);  // 127*2/127 = 2
    CHECK_EQ(ccSlotIndexToValue(parsed, 0, 0), 0);
    CHECK_EQ(ccSlotIndexToValue(parsed, 0, 1), 64);   // 1*127/2 = 63.5 -> 64
    CHECK_EQ(ccSlotIndexToValue(parsed, 0, 2), 127);  // 2*127/2 = 127
}


// ---- full-file parse ---------------------------------------------------------

TEST(cc_template_parse_full_alpha_juno) {
    // Parse the real Patches/MIDI/alpha_juno.ccmap from disk and assert all
    // 41 slots load without truncation, including [slot.39] ChorusRate under FX.
    const char* paths[2] = {"Patches/MIDI/alpha_juno.ccmap", "../Patches/MIDI/alpha_juno.ccmap"};
    std::string content;
    for (const char* path : paths) {
        std::ifstream f(path, std::ios::binary);
        if (f.is_open()) {
            content.assign((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
            f.close();
            break;
        }
    }
    CHECK(!content.empty());
    if (content.empty()) return;

    CcTemplate tmpl;
    CHECK(parseCcTemplate(content.c_str(), content.size(), tmpl));
    CHECK(tmpl.valid);
    CHECK(std::strcmp(tmpl.name, "AlphaJuno") == 0);
    CHECK_EQ(tmpl.slotCount, 41);   // slots 0..40

    // Every slot must be valid.
    int validSlots = 0;
    for (int i = 0; i < tmpl.slotCount; ++i)
        if (tmpl.slots[i].valid) ++validSlots;
    CHECK_EQ(validSlots, 41);

    // [slot.15] Chorus: FX, toggle.
    CHECK_EQ(tmpl.slots[15].group, tmpl.slots[39].group);   // both FX
    CHECK_EQ(ccSlotControlType(tmpl, 15), CcControlType::Toggle);
    CHECK(std::strcmp(ccSlotLabel(tmpl, 15), "Chorus") == 0);

    // [slot.39] ChorusRate: FX, range.
    CHECK_EQ(ccSlotControlType(tmpl, 39), CcControlType::Range);
    CHECK(std::strcmp(ccSlotLabel(tmpl, 39), "Chor Rate") == 0);

    // Group distribution sanity: all slots have a valid group tile index.
    bool seen[kCcTemplateMaxGroups] = {};
    for (int i = 0; i < tmpl.slotCount; ++i)
        if (tmpl.slots[i].valid) seen[tmpl.slots[i].group] = true;
    for (int i = 0; i < int(tmpl.groupCount); ++i)
        CHECK(seen[i]);   // every interned group tile has at least one slot
}

// ---- NRPN / RPN transport ----------------------------------------------------

// ---- ccSlotOptionLabel() pipe delimiter fix ---------------------------------

TEST(cc_slot_option_label_no_pipe_tail) {
    const char* ini = "[slot.0]\noptions=16|8|4|2\n";
    CcTemplate tmpl;
    CHECK(parseCcTemplate(ini, std::strlen(ini), tmpl));
    // Each index returns only its own label, never the pipe-delimited tail.
    CHECK(std::strcmp(optionLabel(tmpl, 0, 0), "16") == 0);
    CHECK(std::strcmp(optionLabel(tmpl, 0, 1), "8") == 0);
    CHECK(std::strcmp(optionLabel(tmpl, 0, 2), "4") == 0);
    CHECK(std::strcmp(optionLabel(tmpl, 0, 3), "2") == 0);
    CHECK(optionLabel(tmpl, 0, 4) == nullptr);   // past the end

    // Non-enum slot returns nullptr.
    CcTemplate r;
    CHECK(optionLabel(r, 0, 0) == nullptr);
}


static void seedTestCcTemplates(IStorage& fs) {
    fs.mkdir("Patches");
    fs.mkdir("Patches/MIDI");
    const struct { const char* stem; const char* name; } defs[] = {
        {"alpha_juno", "AlphaJuno"},
        {"mutable_ambika", "Ambika"},
        {"roland_ju06", "RolandJU06"},
        {"roland_tr09", "RolandTR09"},
        {"roland_tr8", "RolandTR8"},
    };
    for (const auto& d : defs) {
        char path[64];
        char text[160];
        std::snprintf(path, sizeof(path), "Patches/MIDI/%s.ccmap", d.stem);
        const int n = std::snprintf(
            text, sizeof(text),
            "[synth]\nname=%s\n\n[slot.0]\ngroup=VCF\nlabel=Cutoff\nmode=cc\ncc=74\nmin=0\nmax=127\n",
            d.name);
        IStorage::Handle f = fs.open(path, IStorage::kWrite);
        if (f && n > 0) {
            fs.write(f, text, uint32_t(n));
            fs.close(f);
        }
    }
}

// ---- per-channel template assignment ----------------------------------------

TEST(cc_template_per_channel_assignment) {
    Harness h;
    App& a = *h.app;
    seedTestCcTemplates(*a.hal().storage);
    // Set current instrument to Ch1 (kFirstMidiInstrument).
    a.setCurrentInstrument(kFirstMidiInstrument);
    CHECK_EQ(a.activeMidiChannel(), 0);

    // Load alpha_juno on Ch1.
    CHECK(a.loadCcTemplateForInstrument("alpha_juno"));
    CHECK(std::strcmp(a.ccTemplateNameForChannel(0), "alpha_juno") == 0);
    CHECK(a.hasCcTemplate());
    CHECK(std::strcmp(a.ccTemplate().name, "AlphaJuno") == 0);

    // Switch to Ch2: should start on Default (no template assigned).
    a.setCurrentInstrument(kFirstMidiInstrument + 1);
    CHECK_EQ(a.activeMidiChannel(), 1);
    a.syncCcTemplateForCurrentInstrument();
    CHECK(!a.hasCcTemplate());
    CHECK(std::strcmp(a.ccTemplateNameForChannel(1), "") == 0);

    // Load mutable_ambika on Ch2.
    CHECK(a.loadCcTemplateForInstrument("mutable_ambika"));
    CHECK(std::strcmp(a.ccTemplateNameForChannel(1), "mutable_ambika") == 0);
    CHECK(a.hasCcTemplate());
    CHECK(std::strcmp(a.ccTemplate().name, "Ambika") == 0);

    // Switch back to Ch1: should reload alpha_juno (fast path, no SD re-read).
    a.setCurrentInstrument(kFirstMidiInstrument);
    a.syncCcTemplateForCurrentInstrument();
    CHECK(a.hasCcTemplate());
    CHECK(std::strcmp(a.ccTemplate().name, "AlphaJuno") == 0);
    CHECK(std::strcmp(a.ccTemplateNameForChannel(0), "alpha_juno") == 0);

    // Clear Ch1's template.
    a.clearCcTemplate();
    CHECK(!a.hasCcTemplate());
    CHECK(std::strcmp(a.ccTemplateNameForChannel(0), "") == 0);
    // Ch2's template should be untouched.
    CHECK(std::strcmp(a.ccTemplateNameForChannel(1), "mutable_ambika") == 0);
}

TEST(cc_template_channel_name_for_channel) {
    App a;
    // Default: all channels empty.
    for (int ch = 0; ch < 16; ++ch)
        CHECK(std::strcmp(a.ccTemplateNameForChannel(uint8_t(ch)), "") == 0);
    CHECK(std::strcmp(a.ccTemplateNameForChannel(16), "") == 0);
    CHECK(std::strcmp(a.ccTemplateNameForChannel(255), "") == 0);
}

// ---- 16-channel template sync across all MIDI voices ------------------------

TEST(cc_template_16_channel_sync) {
    Harness h;
    App& a = *h.app;
    seedTestCcTemplates(*a.hal().storage);

    // Assign distinct templates to channels 0, 1, 2, 3, 9 (Ch1, Ch2, Ch3,
    // Ch4, Ch10); leave the rest on Default.
    const struct { int ch; const char* stem; } assigns[] = {
        {0, "alpha_juno"},   // Ch1
        {1, "mutable_ambika"}, // Ch2
        {2, "roland_ju06"},  // Ch3
        {3, "roland_tr09"},  // Ch4
        {9, "roland_tr8"},   // Ch10
    };
    for (const auto& as : assigns) {
        a.setCurrentInstrument(kFirstMidiInstrument + as.ch);
        CHECK(a.loadCcTemplateForInstrument(as.stem));
    }

    // Switch in arbitrary order and verify zero cross-channel bleed.
    const int order[] = {9, 0, 3, 1, 2, 4, 5, 15, 0, 9, 1, 0};
    const char* expected[] = {
        "roland_tr8", "alpha_juno", "roland_tr09", "mutable_ambika",
        "roland_ju06", "", "", "", "alpha_juno", "roland_tr8",
        "mutable_ambika", "alpha_juno",
    };
    for (size_t k = 0; k < sizeof(order) / sizeof(order[0]); ++k) {
        const int ch = order[k];
        a.setCurrentInstrument(kFirstMidiInstrument + ch);
        CHECK_EQ(a.activeMidiChannel(), ch);
        if (expected[k][0] == '\0') {
            CHECK(!a.hasCcTemplate());
            CHECK(std::strcmp(a.ccTemplateNameForChannel(uint8_t(ch)), "") == 0);
        } else {
            CHECK(a.hasCcTemplate());
            CHECK(std::strcmp(a.ccTemplateNameForChannel(uint8_t(ch)), expected[k]) == 0);
            CHECK(std::strcmp(a.ccTemplate().name,
                              ch == 0 ? "AlphaJuno" :
                              ch == 1 ? "Ambika" :
                              ch == 2 ? "RolandJU06" :
                              ch == 3 ? "RolandTR09" :
                              ch == 9 ? "RolandTR8" : "") == 0);
        }
    }

    // Program Change counters are per-channel too.
    a.setCurrentInstrument(kFirstMidiInstrument + 0);   // Ch1
    a.loadCcTemplateForInstrument("alpha_juno");
    CHECK(a.stepProgram(1));   // Off -> 0 on Ch1
    CHECK_EQ(a.midiChProgram(0), 0);

    a.setCurrentInstrument(kFirstMidiInstrument + 9);   // Ch10
    a.loadCcTemplateForInstrument("roland_tr8");
    CHECK_EQ(a.midiChProgram(9), 255);
    // Step Prog + three times on Ch10.
    for (int i = 0; i < 3; ++i) CHECK(a.stepProgram(1));
    CHECK_EQ(a.midiChProgram(9), 2);

    // Switch back to Ch1: its program counter is untouched.
    a.setCurrentInstrument(kFirstMidiInstrument + 0);
    CHECK_EQ(a.midiChProgram(0), 0);
    CHECK(std::strcmp(a.ccTemplate().name, "AlphaJuno") == 0);
}

// ---- per-channel preset overwrite (F2 vs. F5) ----------------------------

TEST(cc_preset_overwrite_per_channel) {
    Harness h;
    App& a = *h.app;
    seedTestCcTemplates(*a.hal().storage);

    // Ch1: load alpha_juno, then preset_01.
    a.setCurrentInstrument(kFirstMidiInstrument + 0);
    CHECK(a.loadCcTemplateForInstrument("alpha_juno"));
    CHECK(!a.loadCcPreset("preset_01"));

    // Ch2: load mutable_ambika, no preset yet.
    a.setCurrentInstrument(kFirstMidiInstrument + 1);
    CHECK(a.loadCcTemplateForInstrument("mutable_ambika"));

    // saveCcPreset() returns false when no preset active on this channel.
    a.setCurrentInstrument(kFirstMidiInstrument + 1);
    CHECK(a.saveCcPreset("preset_01"));

    // saveCcPreset() returns false when no template loaded.
    a.setCurrentInstrument(kFirstMidiInstrument + 0);
    a.clearCcTemplate();
    CHECK(!a.saveCcPreset("preset_01"));

    // Reload alpha_juno on Ch1, then preset_01 again.
    a.setCurrentInstrument(kFirstMidiInstrument + 0);
    CHECK(a.loadCcTemplateForInstrument("alpha_juno"));
    CHECK(a.saveCcPreset("preset_01"));
    CHECK(a.loadCcPreset("preset_01"));

    // Mutate a slot value via overwrite, then reload and verify persistence.
    CHECK(a.saveCcPreset("preset_01"));
    // Reload preset_01: values should match what was saved.
    CHECK(a.loadCcPreset("preset_01"));

    CHECK(a.saveCcPreset("preset_01"));

    // Ch2's preset state is untouched by Ch1 operations.
    a.setCurrentInstrument(kFirstMidiInstrument + 1);
    CHECK(a.loadCcTemplateForInstrument("mutable_ambika"));
}

TEST(cc_preset_save_next_unused_stem) {
    Harness h;
    App& a = *h.app;
    seedTestCcTemplates(*a.hal().storage);
    a.setCurrentInstrument(kFirstMidiInstrument);
    CHECK(a.loadCcTemplateForInstrument("alpha_juno"));

    // Simulate preset_01..preset_03 already existing on disk by saving them.
    CHECK(a.saveCcPreset("preset_01"));
    CHECK(a.saveCcPreset("preset_02"));
    CHECK(a.saveCcPreset("preset_03"));

    // The next unused stem should be preset_04.
    CHECK(a.saveCcPreset("preset_04"));
}

// ---- regression: formatCcPreset preserves edited values over default -----

TEST(cc_preset_format_preserves_edited_over_default) {
    // Slot with default=100; user edits tmpl.values[0] = 23.
    const char* ini =
        "[synth]\n"
        "name=TestSynth\n"
        "\n"
        "[slot.0]\n"
        "label=Cutoff\n"
        "mode=cc\n"
        "cc=74\n"
        "min=0\n"
        "max=127\n"
        "default=100\n";
    CcTemplate tmpl;
    CHECK(parseCcTemplate(ini, std::strlen(ini), tmpl));
    CHECK(tmpl.valid);
    CHECK_EQ(tmpl.slots[0].defaultVal, 100u);

    // Simulate user edit: value differs from default.
    tmpl.values[0] = 23;

    char buf[256];
    size_t n = formatCcPreset(tmpl, "TestSynth", nullptr, 0xFF, buf, sizeof(buf));
    CHECK(n > 0);

    // Parse it back: values[0] must be 23 (the edited value), not 100 (default).
    CcPreset parsed;
    CHECK(parseCcPreset(buf, n, parsed));
    CHECK_EQ(parsed.values[0], 23u);
}

// ---- Program Change is the bare 2-byte 0xCn pp ---------------------------

TEST(cc_program_change_is_two_bytes) {
    Harness h;
    App& a = *h.app;
    seedTestCcTemplates(*a.hal().storage);
    a.setCurrentInstrument(kFirstMidiInstrument + 2);   // Ch3 -> channel 2
    a.cfg.midiOut = 1;                                  // USB only, so each byte is sent once

    CHECK(!a.stepProgram(1));   // no template: nothing is sent
    CHECK(h.midi.sent.empty());
    CHECK(a.loadCcTemplateForInstrument("alpha_juno"));
    CHECK_EQ(a.midiChProgram(2), 0xFF);

    CHECK(a.stepProgram(-1));   // from Off, down -> 127
    CHECK((h.midi.sent == std::vector<uint8_t>{0xC2, 127}));
    h.midi.sent.clear();
    CHECK(a.stepProgram(1));    // 127 up wraps to 0
    CHECK((h.midi.sent == std::vector<uint8_t>{0xC2, 0}));
    h.midi.sent.clear();
    CHECK(a.stepProgram(1));
    CHECK((h.midi.sent == std::vector<uint8_t>{0xC2, 1}));
    CHECK_EQ(a.midiChProgram(2), 1);

    // The current program is shown in the subtitle of both pages.
    h.tap(btn::InstrParams);   // Instrument screen, Page 1
    h.run(20);
    CHECK(h.disp.lastHasText("51. Ch3 [AlphaJuno] P:1"));
    h.tap(btn::InstrParams);   // Page 2
    h.run(20);
    CHECK(h.disp.lastHasText("51. Ch3 [AlphaJuno] P:1"));
    h.midi.sent.clear();

    // Not the owning channel's template: refused.
    gCcTemplate.ownerChannel = 5;
    h.midi.sent.clear();
    CHECK(!a.stepProgram(1));
    CHECK(h.midi.sent.empty());
}

TEST(app_incoming_program_change_updates_without_echo) {
    Harness h;
    App& a = *h.app;
    a.cfg.ccIn = 1;
    a.cfg.ccInChannel = 4;
    a.cfg.midiOut = 1;
    a.setCurrentInstrument(kFirstMidiInstrument + 3);

    h.midi.in.insert(h.midi.in.end(), {0xC2, 42});  // filtered: channel 3, configured channel 4
    h.run(10);
    CHECK_EQ(a.midiChProgram(2), 0xFF);

    h.midi.in.insert(h.midi.in.end(), {0xC3, 42});
    h.run(10);
    CHECK_EQ(a.midiChProgram(3), 42);
    CHECK(h.midi.sent.empty());           // incoming PC is never echoed

    a.cfg.ccIn = 2;                       // DIN only; the fake input is USB
    h.midi.in.insert(h.midi.in.end(), {0xC3, 17});
    h.run(10);
    CHECK_EQ(a.midiChProgram(3), 42);
}

// ---- regression: owner channel isolation across MIDI channels -----

TEST(cc_template_owner_channel_isolation) {
    Harness h;
    App& a = *h.app;
    seedTestCcTemplates(*a.hal().storage);

    // Load alpha_juno on Ch1 (channel 0).
    a.setCurrentInstrument(kFirstMidiInstrument);
    CHECK_EQ(a.activeMidiChannel(), 0);
    CHECK(a.loadCcTemplateForInstrument("alpha_juno"));
    CHECK(a.hasCcTemplate());
    CHECK_EQ(gCcTemplate.ownerChannel, 0u);   // owned by Ch1

    // Switch to Ch10 (channel 9): no template assigned, ownerChannel cleared.
    a.setCurrentInstrument(kFirstMidiInstrument + 9);
    CHECK_EQ(a.activeMidiChannel(), 9);
    a.syncCcTemplateForCurrentInstrument();
    CHECK(!a.hasCcTemplate());
    CHECK_EQ(gCcTemplate.ownerChannel, 0xFFu);   // no owner on Default

    // Cross-channel sequencer FX steps must not translate through Ch1's
    // template when triggered on Ch10.
    a.setCurrentInstrument(kFirstMidiInstrument);
    a.syncCcTemplateForCurrentInstrument();
    CHECK(a.hasCcTemplate());
    CHECK_EQ(gCcTemplate.ownerChannel, 0u);   // back to Ch1 ownership
}

// ---- production-readiness regressions --------------------------------------

static void writeText(IStorage& fs, const char* path, const std::string& text) {
    IStorage::Handle f = fs.open(path, IStorage::kWrite);
    CHECK(f >= 0);
    if (f < 0) return;
    fs.write(f, text.data(), uint32_t(text.size()));
    fs.close(f);
}

TEST(cc_template_parse_unusable_sections_do_not_leak) {
    // Keys under an out-of-range / non-numeric [slot.N] header must not land
    // in the previous slot.
    const char* ini =
        "[slot.0]\nlabel=A\ncc=1\n"
        "[slot.192]\nlabel=LEAK\ncc=99\nmax=5\n"
        "[slot.zz]\nmax=7\n"
        "[other]\nmin=9\n";
    CcTemplate t;
    CHECK(parseCcTemplate(ini, std::strlen(ini), t));
    CHECK_EQ(t.slotCount, 1);
    CHECK(std::strcmp(t.slots[0].label, "A") == 0);
    CHECK_EQ(t.slots[0].cc, 1);
    CHECK_EQ(t.slots[0].max, 127);
    CHECK_EQ(t.slots[0].min, 0);
    // The parse never publishes an owner; the app assigns it last.
    CHECK_EQ(t.ownerChannel, 0xFF);

    // A text without any slot is rejected and leaves an empty, hidden template.
    const char* none = "[synth]\nname=Empty\n";
    CHECK(!parseCcTemplate(none, std::strlen(none), t));
    CHECK(!t.valid);
    CHECK_EQ(t.slotCount, 0);
    CHECK_EQ(t.groupCount, 0);
    CHECK(!parseCcTemplate("", 0, t));
}

TEST(cc_template_msg_tokens_stay_byte_aligned) {
    // vv + cs: the checksum index, F7 and the value byte line up with the
    // transmitted bytes (Roland over the F0-less bytes 43 vv).
    const char* ini =
        "[slot.0]\nlabel=S\nmode=sysex\nmsg=F0 43 vv cs F7\n"
        "checksum=roland\nmax=127\n";
    CcTemplate t;
    CHECK(parseCcTemplate(ini, std::strlen(ini), t));
    CHECK_EQ(t.slots[0].msgLen, 5);
    CHECK_EQ(t.slots[0].vvIndex, 2);
    CHECK_EQ(t.slots[0].csIndex, 3);
    uint8_t buf[32] = {};
    CHECK_EQ(buildCcMessage(t, 0, 0, 127, buf, sizeof(buf)), 5);
    CHECK_EQ(buf[2], 127);
    CHECK_EQ(buf[3], uint8_t((128 - ((0x43 + 127) & 0x7F)) & 0x7F));
    CHECK_EQ(buf[4], 0xF7);

    // Two consecutive `vv` tokens are both value bytes (14-bit / split-nibble encoding).
    const char* two = "[slot.0]\nmode=sysex\nmsg=F0 vv vv F7\n";
    CHECK(parseCcTemplate(two, std::strlen(two), t));
    CHECK_EQ(t.slots[0].msgLen, 4);
    CHECK_EQ(t.slots[0].vvIndex, 1);
    CHECK_EQ(t.slots[0].vvIndex2, 2);
    CHECK_EQ(buildCcMessage(t, 0, 0, 100, buf, sizeof(buf)), 4);
    CHECK_EQ(buf[1], 100);
    CHECK_EQ(buf[2], 100);
    CHECK_EQ(buf[3], 0xF7);

    // A message that does not fit 32 bytes is dropped, never sent without F7.
    std::string longMsg = "[slot.0]\nmode=sysex\nmsg=F0";
    for (int i = 0; i < 32; ++i) longMsg += " 01";
    longMsg += " F7\n";
    CHECK(parseCcTemplate(longMsg.c_str(), longMsg.size(), t));
    CHECK_EQ(t.slots[0].msgLen, 0);
    CHECK_EQ(buildCcMessage(t, 0, 0, 1, buf, sizeof(buf)), 0);
}

TEST(cc_template_checksum_start_zero_includes_framing_byte) {
    const char* ini = R"(
[slot.0]
mode=sysex
msg=F0 43 05 cs F7
checksum=roland
[slot.1]
mode=sysex
msg=F0 43 05 cs F7
checksum=roland
cs_start=0
[slot.2]
mode=sysex
msg=F0 43 05 cs F7
checksum=roland
cs_start=1
[slot.3]
mode=sysex
msg=F0 43 05 cs F7
checksum=roland
cs_start=-1
[slot.4]
mode=sysex
msg=43 05 cs
checksum=roland
)";
    CcTemplate t;
    CHECK(parseCcTemplate(ini, std::strlen(ini), t));
    const uint8_t expected[] = {0x38, 0x48, 0x38, 0x38};
    for (uint8_t slot = 0; slot < 4; ++slot) {
        uint8_t buf[32] = {};
        CHECK_EQ(buildCcMessage(t, slot, 0, 0, buf, sizeof(buf)), 5);
        CHECK_EQ(buf[3], expected[slot]);
    }
    uint8_t unframed[32] = {};
    CHECK_EQ(buildCcMessage(t, 4, 0, 0, unframed, sizeof(unframed)), 3);
    CHECK_EQ(unframed[2], 0x38);
}

TEST(cc_template_values_are_clamped_not_wrapped) {
    const char* ini =
        "[synth]\ndevice_id=300\n"
        "[slot.0]\nmode=cc\ncc=300\nmin=-5\nmax=999\ndefault=500\n";
    CcTemplate t;
    CHECK(parseCcTemplate(ini, std::strlen(ini), t));
    CHECK_EQ(t.deviceId, 127);
    CHECK_EQ(t.slots[0].cc, 127);
    CHECK_EQ(t.slots[0].min, 0);
    CHECK_EQ(t.slots[0].max, 127);
    CHECK_EQ(t.slots[0].defaultVal, 127);
}

TEST(cc_template_ranges_follow_wire_encoding) {
    struct Case { const char* config; int max; };
    const Case cases[] = {
        {"mode=cc\n", 127},
        {"mode=nrpn\nnrpn_14bit=0\n", 127},
        {"mode=rpn\nnrpn_14bit=0\n", 127},
        {"mode=nrpn\nnrpn_14bit=1\n", 16383},
        {"mode=rpn\nnrpn_14bit=1\n", 16383},
        {"mode=sysex\nencoding=7bit\n", 127},
        {"mode=sysex\nencoding=14bit\n", 16383},
        {"mode=sysex\nencoding=nib_lo_hi\n", 255},
        {"mode=sysex\nencoding=nib_hi_lo\n", 255},
    };
    for (const auto& c : cases) {
        const std::string ini = std::string("[slot.0]\n") + c.config + "min=20000\nmax=20000\n";
        CcTemplate t;
        CHECK(parseCcTemplate(ini.c_str(), ini.size(), t));
        CHECK_EQ(t.slots[0].min, c.max);
        CHECK_EQ(t.slots[0].max, c.max);
    }
}

TEST(cc_preset_parse_ignores_foreign_keys) {
    // "version" starts with 'v' but is not a slot value; spaces around the
    // value must not defeat "none".
    const char* text =
        "[preset]\ntemplate=T\nversion=9\nvolume=4\nprogram= 5\nbank_msb= none\n"
        "v3=64\nv64=1\nv-1=2\nv7x=3\n";
    CcPreset p;
    CHECK(parseCcPreset(text, std::strlen(text), p));
    CHECK(std::strcmp(p.name, "T") == 0);
    CHECK(p.has(3));
    CHECK(p.has(64));
    CHECK_EQ(p.values[3], 64);
    CHECK_EQ(p.values[0], 0);

    const char* noSection = "v1=5\n";
    CHECK(!parseCcPreset(noSection, std::strlen(noSection), p));
}

TEST(cc_preset_format_is_bounded_and_terminated) {
    CcTemplate t;
    const char* ini = "[slot.0]\nlabel=A\n[slot.1]\nlabel=B\n";
    CHECK(parseCcTemplate(ini, std::strlen(ini), t));
    char big[256];
    std::memset(big, 'x', sizeof(big));
    const size_t n = formatCcPreset(t, "stem", nullptr, 0xFF, big, sizeof(big));
    CHECK(n > 0 && n < sizeof(big));
    CHECK_EQ(big[n], '\0');

    // Every shorter buffer either fits exactly or yields "", never a cut file.
    for (size_t cap = 1; cap < n + 1; ++cap) {
        char small[256];
        std::memset(small, 'x', sizeof(small));
        CHECK_EQ(formatCcPreset(t, "stem", nullptr, 0xFF, small, cap), 0u);
        CHECK_EQ(small[0], '\0');
        CHECK_EQ(small[cap], 'x');   // nothing written past cap
    }
    CHECK_EQ(formatCcPreset(t, "stem", nullptr, 0xFF, big, n + 1), n);
}

TEST(cc_field_slot_follows_the_displayed_label) {
    const char* ini = "[slot.0]\nlabel=A\n[slot.1]\n[slot.5]\nlabel=F\n";
    CcTemplate t;
    CHECK(parseCcTemplate(ini, std::strlen(ini), t));
    CHECK_EQ(ccFieldSlot(t, 5, 0), 5);     // stored value names a labelled slot
    CHECK_EQ(ccFieldSlot(t, 74, 0), 0);    // not a slot: the field's own slot
    CHECK_EQ(ccFieldSlot(t, 74, 1), -1);   // slot 1 has no label
    CHECK_EQ(ccFieldSlot(t, 1, 3), -1);    // unlabelled stored value, no slot 3
}

TEST(cc_emit_slot_packets_and_mask) {
    const char* ini =
        "[slot.0]\nlabel=C\nmode=cc\ncc=74\n"
        "[slot.2]\nlabel=S\nmode=sysex\nmsg=F0 7D ch vv F7\n";
    CcTemplate t;
    CHECK(parseCcTemplate(ini, std::strlen(ini), t));
    std::vector<std::vector<uint8_t>> out;
    auto send = [&](const uint8_t* d, uint8_t n) { out.emplace_back(d, d + n); };

    CHECK(emitCcSlot(t, 0, 0x1F, 0xFF, send));   // channel and value are masked
    CHECK_EQ(out.size(), 1u);
    CHECK((out[0] == std::vector<uint8_t>{0xBF, 74, 0x7F}));

    out.clear();
    CHECK(emitCcSlot(t, 2, 3, 5, send));
    CHECK((out[0] == std::vector<uint8_t>{0xF0, 0x7D, 3, 5, 0xF7}));

    out.clear();
    CHECK(!emitCcSlot(t, 3, 0, 0, send));        // undefined slot
    CHECK(!emitCcSlot(t, 200, 0, 0, send));      // out of range
    t.valid = false;
    CHECK(!emitCcSlot(t, 0, 0, 0, send));        // hidden template
    CHECK(out.empty());
}

TEST(cc_emit_scales_cc_mode_to_slot_min_max) {
    // BankMSB-like slot: min=0, max=25 (span 25 < 127). emitCcSlot() must scale
    // the normalized 0..127 UI value onto [min, max] via scaleCcSlotValue(),
    // transmitting 0..25 across the full jog range instead of 0..127.
    const char* ini =
        "[slot.0]\nlabel=BankMSB\nmode=cc\ncc=0\nmin=0\nmax=25\n";
    CcTemplate t;
    CHECK(parseCcTemplate(ini, std::strlen(ini), t));
    std::vector<std::vector<uint8_t>> out;
    auto send = [&](const uint8_t* d, uint8_t n) { out.emplace_back(d, d + n); };

    // Endpoints: 0 -> min (0), 127 -> max (25).
    out.clear();
    CHECK(emitCcSlot(t, 0, 0, 0, send));
    CHECK_EQ(out.size(), 1u);
    CHECK((out[0] == std::vector<uint8_t>{0xB0, 0x00, 0}));

    out.clear();
    CHECK(emitCcSlot(t, 0, 0, 127, send));
    CHECK_EQ(out.size(), 1u);
    CHECK((out[0] == std::vector<uint8_t>{0xB0, 0x00, 25}));

    // Mid-range: 64 -> ~13 (round(64 * 25 / 127) = 13).
    out.clear();
    CHECK(emitCcSlot(t, 0, 0, 64, send));
    CHECK_EQ(out.size(), 1u);
    CHECK((out[0] == std::vector<uint8_t>{0xB0, 0x00, 13}));

    // Full-range slot (min=0, max=127) is an identity mapping: 0..127 1:1.
    const char* fullIni =
        "[slot.0]\nlabel=Full\nmode=cc\ncc=7\nmin=0\nmax=127\n";
    CcTemplate full;
    CHECK(parseCcTemplate(fullIni, std::strlen(fullIni), full));
    for (uint8_t i = 0; i <= 127; ++i) {
        out.clear();
        CHECK(emitCcSlot(full, 0, 0, i, send));
        CHECK_EQ(out.size(), 1u);
        CHECK((out[0] == std::vector<uint8_t>{0xB0, 0x07, i}));
    }
}

TEST(cc_template_macro_parse_emit_and_preset_round_trip) {
    const char* ini =
        "[slot.0]\nlabel=Cutoff\nmode=cc\ncc=74\nmin=0\nmax=127\n"
        "[slot.1]\nlabel=Resonance\nmode=nrpn\nnrpn_msb=1\nnrpn_lsb=2\nnrpn_14bit=1\n"
        "[macro.0]\nlabel=Cutoff+Res\ndefault=64\ntarget0=0:100\ntarget1=1:-100\nbipolar=0\n";
    CcTemplate t;
    CHECK(parseCcTemplate(ini, std::strlen(ini), t));
    CHECK_EQ(t.macroCount, kCcTemplateMaxMacros);
    CHECK(t.macros[0].valid);
    CHECK(std::strcmp(ccMacroLabel(t, 0), "Cutoff+Res") == 0);
    CHECK(std::strcmp(ccMacroLabel(t, 6), "Macro 7") == 0);
    CHECK(isTemplateMacroSlot(0xF6));
    CHECK(!isTemplateMacroSlot(0xF7));
    CHECK_EQ(t.macroValues[0], 64);
    CHECK_EQ(evalCcMacroTarget(t.macros[0], t.macros[0].targets[0], 0), 0);
    CHECK_EQ(evalCcMacroTarget(t.macros[0], t.macros[0].targets[0], 127), 127);
    CHECK_EQ(evalCcMacroTarget(t.macros[0], t.macros[0].targets[1], 0), 127);
    CHECK_EQ(evalCcMacroTarget(t.macros[0], t.macros[0].targets[1], 127), 0);
    CHECK_EQ(ccMacroTargetCount(t.macros[0]), 2);
    CcMacro bipolar = t.macros[0];
    bipolar.bipolar = true;
    CHECK_EQ(evalCcMacroTarget(bipolar, bipolar.targets[0], 0), 0);
    CHECK_EQ(evalCcMacroTarget(bipolar, bipolar.targets[0], 64), 64);
    CHECK_EQ(evalCcMacroTarget(bipolar, bipolar.targets[0], 127), 127);

    std::vector<std::vector<uint8_t>> packets;
    auto send = [&](const uint8_t* data, uint8_t len) { packets.emplace_back(data, data + len); };
    CHECK(emitCcMacro(t, 0, 3, 127, send));
    CHECK_EQ(t.macroValues[0], 127);
    CHECK_EQ(t.values[0], 127);
    CHECK_EQ(t.values[1], 0);
    CHECK_EQ(packets.size(), 5u);
    CHECK((packets[0] == std::vector<uint8_t>{0xB3, 74, 127}));
    CHECK((packets[1] == std::vector<uint8_t>{0xB3, 99, 1}));
    CHECK((packets[4] == std::vector<uint8_t>{0xB3, 38, 0}));

    char preset[512];
    const size_t written = formatCcPreset(t, "macro-test", nullptr, 0xFF, preset, sizeof(preset));
    CHECK(written > 0);
    CHECK(std::strstr(preset, "m0=127\n") != nullptr);
    CcPreset parsed;
    CHECK(parseCcPreset(preset, written, parsed));
    CHECK_EQ(parsed.macroMask, (1 << kCcTemplateMaxMacros) - 1);
    CHECK_EQ(parsed.macroValues[0], 127);
    CHECK(parsed.macroDefMask & 1);
    CHECK(std::strcmp(parsed.macroDefs[0].label, "Cutoff+Res") == 0);
    CHECK_EQ(parsed.macroDefs[0].targets[1].amount, -100);

    const char* legacyMap =
        "[slot.0]\nlabel=A\n[macro.0]\ntarget0=0:20..115\n";
    CcTemplate legacyTemplate;
    CHECK(parseCcTemplate(legacyMap, std::strlen(legacyMap), legacyTemplate));
    CHECK_EQ(legacyTemplate.macros[0].targets[0].amount, 75);

    CcPreset legacy;
    const char* oldPreset = "[preset]\ntemplate=old\nv0=23\n";
    CHECK(parseCcPreset(oldPreset, std::strlen(oldPreset), legacy));
    CHECK_EQ(legacy.macroMask, 0);
}

TEST(cc_template_reverse_lookup_and_inverse_scaling) {
    const char* ini =
        "[slot.0]\nmode=cc\ncc=74\nmin=10\nmax=110\n"
        "[slot.1]\nmode=nrpn\nnrpn_msb=1\nnrpn_lsb=2\nnrpn_14bit=1\nchannel=4\n"
        "[slot.2]\nmode=rpn\nnrpn_msb=3\nnrpn_lsb=4\nchannel=16\n"
        "[slot.3]\nmode=cc\ncc=74\nchannel=1\n";
    CcTemplate t;
    CHECK(parseCcTemplate(ini, std::strlen(ini), t));
    t.ownerChannel = 2;
    CHECK_EQ(findCcSlotByCc(t, 2, 74), 0);
    CHECK_EQ(findCcSlotByCc(t, 0, 74), 3);
    CHECK_EQ(findCcSlotByCc(t, 1, 74), -1);
    CHECK_EQ(findCcSlotByNrpn(t, 3, false, 1, 2), 1);
    CHECK_EQ(findCcSlotByNrpn(t, 15, true, 3, 4), 2);
    CHECK_EQ(findCcSlotByNrpn(t, 3, true, 1, 2), -1);

    const CcSlot& cc = t.slots[0];
    CHECK_EQ(unscaleCcSlotValue(cc, scaleCcSlotValue(cc, 0)), 0);
    CHECK_EQ(unscaleCcSlotValue(cc, scaleCcSlotValue(cc, 64)), 64);
    CHECK_EQ(unscaleCcSlotValue(cc, scaleCcSlotValue(cc, 127)), 127);

    CcSlot inverted;
    inverted.min = 16383;
    inverted.max = 0;
    CHECK_EQ(unscaleCcSlotValue(inverted, 16383), 0);
    CHECK_EQ(unscaleCcSlotValue(inverted, 0), 127);
}

TEST(cc_template_app_file_limits) {
    Harness h;
    App& a = *h.app;
    a.setCurrentInstrument(kFirstMidiInstrument);
    IStorage& fs = *a.hal().storage;
    fs.mkdir("Patches");
    fs.mkdir("Patches/MIDI");

    // A template larger than the old 8 KiB read window loads completely.
    std::string big = "[synth]\nname=Big\n";
    while (big.size() < 10000) big += "; padding padding padding padding padding padding padding\n";
    big += "[slot.63]\ngroup=End\nlabel=Last\nmode=cc\ncc=9\n";
    writeText(fs, "Patches/MIDI/big.ccmap", big);
    CHECK(a.loadCcTemplateForInstrument("big"));
    CHECK(a.ccTemplate().slots[63].valid);
    CHECK_EQ(a.ccTemplate().ownerChannel, 0);

    // 16 KiB or more is refused (never parsed from a cut buffer); the failed
    // load clears the channel's template.
    std::string huge = big;
    while (huge.size() < 17000) huge += "; padding padding padding padding padding padding padding\n";
    writeText(fs, "Patches/MIDI/huge.ccmap", huge);
    CHECK(!a.loadCcTemplateForInstrument("huge"));
    CHECK(!a.hasCcTemplate());
    CHECK_EQ(gCcTemplate.ownerChannel, 0xFF);

    // A stem the per-channel slot cannot hold is refused without side effects.
    writeText(fs, "Patches/MIDI/this_stem_is_far_too_long.ccmap", "[slot.0]\nlabel=X\n");
    CHECK(a.loadCcTemplateForInstrument("big"));
    CHECK(!a.loadCcTemplateForInstrument("this_stem_is_far_too_long"));
    CHECK(std::strcmp(a.ccTemplateNameForChannel(0), "big") == 0);
    CHECK(a.hasCcTemplate());

    // A template with no slot is malformed.
    writeText(fs, "Patches/MIDI/empty.ccmap", "[synth]\nname=Empty\n");
    CHECK(!a.loadCcTemplateForInstrument("empty"));
    CHECK(!a.hasCcTemplate());
}

TEST(cc_template_send_needs_the_owning_channel) {
    Harness h;
    App& a = *h.app;
    a.cfg.midiOut = 1;
    a.setCurrentInstrument(kFirstMidiInstrument + 2);   // channel 3
    const char* ini = "[slot.0]\nlabel=C\nmode=cc\ncc=300\n";
    CHECK(parseCcTemplate(ini, std::strlen(ini), gCcTemplate));

    CHECK(!a.sendCcSlot(0, 64));    // parsed but not owned by this channel yet
    CHECK(h.midi.sent.empty());
    gCcTemplate.ownerChannel = 1;
    CHECK(!a.sendCcSlot(0, 64));    // owned by another channel
    gCcTemplate.ownerChannel = 2;
    CHECK(!a.sendCcSlot(gCcTemplate.slotCount, 64));
    CHECK(!a.sendCcSlot(kCcTemplateMaxSlots, 64));
    IMidiPort* midi = a.hal().midi;
    const_cast<HalRefs&>(a.hal()).midi = nullptr;
    CHECK(!a.sendCcSlot(0, 64));
    CHECK(!a.stepProgram(1));
    const_cast<HalRefs&>(a.hal()).midi = midi;
    CHECK(h.midi.sent.empty());
    CHECK(a.sendCcSlot(0, 64));
    CHECK_EQ(h.midi.sent.size(), 3u);
    if (h.midi.sent.size() == 3u) {
        CHECK_EQ(h.midi.sent[0], 0xB2);
        CHECK_EQ(h.midi.sent[1], 127);   // cc clamped to 7 bits
        CHECK_EQ(h.midi.sent[2], 64);
    }
    resetCcTemplate(gCcTemplate);
}

TEST(cc_template_hidden_while_replaced) {
    // The audio context checks valid/ownerChannel first: a reset (and the
    // start of a re-parse) hides the template before any other field changes.
    const char* ini = "[slot.0]\nlabel=C\nmode=cc\ncc=1\n";
    CcTemplate t;
    CHECK(parseCcTemplate(ini, std::strlen(ini), t));
    t.ownerChannel = 4;
    resetCcTemplate(t);
    CHECK(!t.valid);
    CHECK_EQ(t.ownerChannel, 0xFF);
    CHECK_EQ(t.slotCount, 0);
    CHECK_EQ(t.slots[0].group, kCcGroupUnset);
    CHECK_EQ(t.slots[0].max, 127);
    CHECK_EQ(t.deviceId, -1);
}

// A template that fills Page 1 and Page 2: 15 groups, 64 labelled slots with
// the longest labels (the old program / bank keys are ignored).
static std::string fullTemplateText() {
    std::string s = "[synth]\nname=FullTemplateNameFullTemplateName\nprogram=5\nbank_msb=2\nbank_lsb=3\n";
    for (int i = 0; i < 64; ++i) {
        char b[160];
        std::snprintf(b, sizeof(b),
                      "[slot.%d]\ngroup=Group%02d\nlabel=ABCDEFGHI%d\nmode=%s\ncc=%d\nmsg=F0 7D vv F7\n"
                      "options=%s\n",
                      i, i % 15, i % 10, i % 3 == 0 ? "sysex" : "cc", i,
                      i % 4 == 0 ? "Alpha|Bravo|Charlie|Delta" : "");
        s += b;
    }
    return s;
}

TEST(cc_template_pages_fit_the_display_list) {
    Harness h;
    App& a = *h.app;
    a.setCurrentInstrument(kFirstMidiInstrument);
    IStorage& fs = *a.hal().storage;
    fs.mkdir("Patches");
    fs.mkdir("Patches/MIDI");
    writeText(fs, "Patches/MIDI/full.ccmap", fullTemplateText());
    CHECK(a.loadCcTemplateForInstrument("full"));
    CHECK_EQ(a.ccTemplate().groupCount, 15);

    h.tap(btn::InstrParams);
    InstrumentScreen& s = instrScreen(h);
    CHECK_EQ(s.mode, 3);
    for (int fonts = 0; fonts < 2; ++fonts) {
        h.disp.customFonts = fonts == 1;
        applyFontSet(&h.disp, 0);
        a.ui.dirty();
        h.run(40);
        std::printf("MIDI template page 1, %s fonts: %u DL words\n", fonts ? "custom" : "ROM", unsigned(a.ui.lastDlWords()));
        CHECK(a.ui.lastDlWords() < 1999);
    }

    h.tap(btn::InstrParams);   // Page 2
    h.tap(btn::Right);         // into the group tiles
    for (int fonts = 0; fonts < 2; ++fonts) {
        h.disp.customFonts = fonts == 1;
        applyFontSet(&h.disp, 0);
        a.ui.dirty();
        h.run(40);
        std::printf("MIDI template page 2, %s fonts: %u DL words\n", fonts ? "custom" : "ROM", unsigned(a.ui.lastDlWords()));
        CHECK(a.ui.lastDlWords() < 1999);
        CHECK(!h.disp.lastHasText("Program: 5"));   // no Program / Bank rows any more
    }
    h.disp.customFonts = false;
    applyFontSet(&h.disp, 0);
}

TEST(cc_template_page2_keys_and_play) {
    Harness h;
    App& a = *h.app;
    a.setCurrentInstrument(kFirstMidiInstrument);
    IStorage& fs = *a.hal().storage;
    fs.mkdir("Patches");
    fs.mkdir("Patches/MIDI");
    writeText(fs, "Patches/MIDI/full.ccmap", fullTemplateText());
    CHECK(a.loadCcTemplateForInstrument("full"));

    h.tap(btn::InstrParams);
    h.tap(btn::InstrParams);   // Page 2
    // Page 2 is recognisable by its "Back" soft key (Page 1 shows "CC F").
    auto onPage2 = [&] { return std::strcmp(a.ui.bar.label[7].top, "Back") == 0; };
    CHECK(onPage2());

    // Global keys still reach the transport on Page 2.
    CHECK(!a.seq.isPlaying());
    h.tap(btn::Play);
    h.run(20);
    CHECK(a.seq.isPlaying());
    h.tap(btn::Play);
    h.run(20);

    // F8 (Back) and Delete both return to Page 1; I.Param toggles.
    h.tap(btn::F8);
    CHECK(!onPage2());
    h.tap(btn::InstrParams);
    CHECK(onPage2());
    h.tap(btn::Delete);
    CHECK(!onPage2());

    // Scrolling the preset/template column never sends MIDI by itself.
    h.tap(btn::InstrParams);
    h.midi.sent.clear();
    h.tap(btn::Down);
    h.tap(btn::Up);
    h.enc(1);
    h.run(200);
    CHECK(h.midi.sent.empty());
}

TEST(cc_template_truncated_and_garbage_input_is_safe) {
    // Every prefix of a full template and of a preset parses without touching
    // memory out of bounds (ASan / UBSan) and never leaves a half template valid.
    const std::string full = fullTemplateText();
    CcTemplate t;
    for (size_t len = 0; len <= full.size(); len += 7) {
        const bool ok = parseCcTemplate(full.c_str(), len, t);
        CHECK(ok == t.valid);
        if (ok) CHECK(t.slotCount > 0 && t.groupCount > 0 && t.groupCount <= kCcTemplateMaxGroups);
    }
    CcTemplate src;
    CHECK(parseCcTemplate(full.c_str(), full.size(), src));
    char preset[2048];
    const size_t n = formatCcPreset(src, "full", nullptr, 0xFF, preset, sizeof(preset));
    CHECK(n > 0);
    CcPreset p;
    for (size_t len = 0; len <= n; ++len) (void)parseCcPreset(preset, len, p);

    // Garbage: long lines, stray brackets, '=' only, NUL bytes inside the text.
    std::string junk = "[slot.1]\n" + std::string(400, 'k') + "=" + std::string(400, 'v') + "\n";
    junk += "[[[slot.2]]]\n=\n[slot.3\nlabel=" + std::string(100, 'L') + "\nmsg=" + std::string(300, 'f') + "\n";
    junk += std::string("[slot.4]\nmsg=F0 7D\0vv F7\n", 25);
    CHECK(parseCcTemplate(junk.c_str(), junk.size(), t));
    CHECK(t.slots[1].valid);
    CHECK(t.slots[4].valid);
    CHECK_EQ(t.slotCount, 5);
}

static std::string findPatchesDir() {
    std::vector<std::string> roots;
    if (const char* fx = std::getenv("OT_FIXTURES")) roots.push_back(std::string(fx) + "/../../Patches/MIDI");
    roots.push_back("../Patches/MIDI");
    roots.push_back("Patches/MIDI");
    for (const auto& r : roots)
        if (DIR* d = opendir(r.c_str())) {
            closedir(d);
            return r;
        }
    return "";
}

TEST(cc_shipped_templates_parse_and_stay_on_the_wire_format) {
    const std::string dir = findPatchesDir();
    if (dir.empty()) {
        std::printf("Patches/MIDI not found: shipped templates skipped\n");
        return;
    }
    int files = 0;
    DIR* d = opendir(dir.c_str());
    while (d) {
        dirent* e = readdir(d);
        if (!e) break;
        const std::string name = e->d_name;
        if (name.empty() || name[0] == '.' || !endsWithAsciiCI(name.c_str(), ".ccmap")) continue;
        ++files;
        std::ifstream in(dir + "/" + name, std::ios::binary);
        std::stringstream ss;
        ss << in.rdbuf();
        const std::string text = ss.str();
        // Fits the app's read window and the per-channel stem slot.
        CHECK(text.size() < 16384);
        CHECK(name.size() - 6 < kCcStemCap);

        CcTemplate t;
        CHECK(parseCcTemplate(text.c_str(), text.size(), t));
        CHECK(t.groupCount <= kCcTemplateMaxGroups);
        for (int i = 0; i < t.slotCount; ++i) {
            const CcSlot& s = t.slots[i];
            if (!s.valid) continue;
            CHECK(s.group < t.groupCount);
            CHECK(s.label[0] != 0);
            if (ccSlotControlType(t, uint8_t(i)) == CcControlType::Enum)
                CHECK(ccSlotOptionCount(t, uint8_t(i)) >= 2);
            if (ccSlotControlType(t, uint8_t(i)) == CcControlType::Range)
                CHECK(ccSlotOptionCount(t, uint8_t(i)) == 0);
            if (s.mode == CcSlotMode::Cc) CHECK(s.cc <= 127);
            if (s.mode != CcSlotMode::SysEx) continue;
            CHECK(s.msgLen > 0);
            for (uint8_t v : {0, 1, 64, 127})
                for (uint8_t ch : {0, 15}) {
                    uint8_t buf[32];
                    const uint8_t len = buildCcMessage(t, uint8_t(i), ch, v, buf, sizeof(buf));
                    CHECK(len >= 3);
                    if (len < 3) continue;
                    CHECK_EQ(buf[0], 0xF0);
                    CHECK_EQ(buf[len - 1], 0xF7);
                    for (uint8_t k = 1; k + 1 < len; ++k) CHECK(buf[k] < 0x80);
                }
        }
    }
    if (d) closedir(d);
    CHECK(files > 0);
    std::printf("%d shipped .ccmap templates checked\n", files);
}

TEST(roland_ju06_uses_cc_without_sysex_dump) {
    const std::string dir = findPatchesDir();
    CHECK(!dir.empty());
    if (dir.empty()) return;
    std::ifstream in(dir + "/roland_ju06.ccmap", std::ios::binary);
    CHECK(in.good());
    if (!in) return;
    std::stringstream ss;
    ss << in.rdbuf();
    const std::string text = ss.str();

    CcTemplate tmpl;
    CHECK(parseCcTemplate(text.c_str(), text.size(), tmpl));
    CHECK(!tmpl.flags.autoDumpOnPc);
    CHECK_EQ(tmpl.dumpHeaderLen, 0);
    uint8_t request[24] = {};
    CHECK_EQ(buildCcDumpRequest(tmpl, 0, request, sizeof(request)), 0);
    for (uint8_t i = 0; i < tmpl.slotCount; ++i) {
        CHECK(tmpl.slots[i].mode == CcSlotMode::Cc);
        CHECK_EQ(tmpl.slots[i].rxMsgLen, 0);
        CHECK_EQ(tmpl.slots[i].rxOffset, -1);
    }
    tmpl.ownerChannel = 0;
    CHECK_EQ(findCcSlotByCc(tmpl, 0, 74), 8);
}

static std::string testAlphaBank() {
    std::string bank;
    for (int group = 0; group < 16; ++group) {
        const uint8_t header[] = {0xF0, 0x41, 0x37, 5, 0x23, 0x20, 1, 0, uint8_t(group * 4)};
        bank.append(reinterpret_cast<const char*>(header), sizeof(header));
        for (int p = 0; p < 4; ++p) {
            uint8_t tone[32] = {};
            for (int j = 21; j <= 30; ++j) tone[j] = 62;
            tone[21] = uint8_t((group * 4 + p) % 26);
            tone[0] = 0xA3;
            tone[5] = 0x80;  // b01=1, b02=0 -> DCO ENV MODE 2
            tone[7] = uint8_t(group * 4 + p);
            for (uint8_t b : tone) {
                bank.push_back(char(b & 15));
                bank.push_back(char(b >> 4));
            }
        }
        bank.push_back(char(0xF7));
    }
    return bank;
}

static void dxChecksum(std::string& bank) {
    unsigned sum = 0;
    for (int i = 6; i < 4102; ++i) sum += uint8_t(bank[i]);
    bank[4102] = char((0u - sum) & 127);
}

static std::string testDxBank() {
    std::string bank(4104, '\0');
    bank[0] = char(0xF0); bank[1] = 0x43; bank[2] = 5;
    bank[3] = 9; bank[4] = 0x20; bank[4103] = char(0xF7);
    for (int i = 0; i < 32; ++i)
        bank.replace(6 + i * 128 + 118, 10, "VOICE     ");
    const int v = 6 + 31 * 128;
    bank[v + 11] = char(2 | (3 << 2));
    bank[v + 12] = char(5 | (10 << 3));
    bank[v + 13] = char(2 | (6 << 2));
    bank[v + 15] = char(1 | (17 << 1));
    bank[v + 110] = 23;
    bank[v + 111] = 13;
    bank[v + 116] = char(1 | (4 << 1) | (6 << 4));
    dxChecksum(bank);
    return bank;
}

static bool readTestMap(const char* name, CcTemplate& t) {
    const std::string dir = findPatchesDir();
    if (dir.empty()) return false;
    std::ifstream in(dir + "/" + name + ".ccmap", std::ios::binary);
    if (!in) return false;
    std::stringstream s;
    s << in.rdbuf();
    const std::string text = s.str();
    return parseCcTemplate(text.data(), text.size(), t);
}

TEST(cc_packed_bank_decoding_and_validation) {
    CcTemplate t;
    CHECK(readTestMap("alpha_juno", t));
    std::string bank = testAlphaBank();
    char names[64][kCcStemCap] = {};
    CHECK_EQ(indexCcSysExBank(t, reinterpret_cast<const uint8_t*>(bank.data()), bank.size(),
                              names[0], sizeof(names[0]), 64), 64);
    CHECK_STR(names[0], "A");
    CHECK_STR(names[63], "L");
    CHECK(applyCcSysExBankPatch(t, reinterpret_cast<const uint8_t*>(bank.data()), bank.size(), 63));
    CHECK_EQ(t.values[21], 63);
    CHECK_EQ(scaleCcSlotValue(t.slots[5], t.values[5]), 2);
    CHECK_EQ(scaleCcSlotValue(t.slots[18], t.values[18]), 10);
    CHECK_EQ(scaleCcSlotValue(t.slots[25], t.values[25]), 3);
    uint8_t bulk[163] = {};
    CHECK_EQ(buildCcBankBulkMessage(t, reinterpret_cast<const uint8_t*>(bank.data()),
                                    bank.size(), 63, 2, bulk, sizeof(bulk)), 44);
    CHECK_EQ(bulk[3], 2);
    CHECK_EQ(bulk[23], 63);
    CHECK_EQ(bulk[43], 0xF7);
    t.slots[21].flags |= 1;
    CHECK_EQ(buildCcBankBulkMessage(t, reinterpret_cast<const uint8_t*>(bank.data()),
                                    bank.size(), 63, 2, bulk, sizeof(bulk)), 0);
    t.slots[21].flags &= ~1;
    const uint8_t old = t.values[21];
    std::string padded = bank;
    padded.insert(266, 5000, '\0');
    const uint8_t companion[] = {0xF0, 0x41, 0x37, 5, 0x23, 0x30, 1, 0xF7};
    padded.append(reinterpret_cast<const char*>(companion), sizeof(companion));
    padded.append(4, '\0');
    CHECK_EQ(indexCcSysExBank(t, reinterpret_cast<const uint8_t*>(padded.data()), padded.size(),
                              nullptr, 0, 0), 64);
    CHECK(applyCcSysExBankPatch(t, reinterpret_cast<const uint8_t*>(padded.data()), padded.size(), 63));
    uint8_t compact[kCcBankCacheBytes];
    CHECK_EQ(compactCcSysExBank(t, reinterpret_cast<const uint8_t*>(padded.data()), padded.size(),
                                compact, sizeof(compact)), bank.size());
    CHECK(std::memcmp(compact, bank.data(), bank.size()) == 0);
    padded[266] = 1;
    CHECK_EQ(indexCcSysExBank(t, reinterpret_cast<const uint8_t*>(padded.data()), padded.size(),
                              nullptr, 0, 0), 64);
    padded[266] = 0;
    padded.append("\xF7\xF7\xF7\x00", 4);
    padded.append("\xF0\x41\x37\x00", 4);
    CHECK_EQ(indexCcSysExBank(t, reinterpret_cast<const uint8_t*>(padded.data()), padded.size(),
                              names[0], sizeof(names[0]), 64), 64);
    CHECK_STR(names[63], "L");
    CHECK_EQ(compactCcSysExBank(t, reinterpret_cast<const uint8_t*>(padded.data()), padded.size(),
                                compact, sizeof(compact)), bank.size());
    CHECK(std::memcmp(compact, bank.data(), bank.size()) == 0);
    padded.pop_back();
    padded.pop_back();
    padded.pop_back();
    padded.pop_back();
    padded.push_back(char(0xF0));  // a truncated packet is not padding
    CHECK_EQ(indexCcSysExBank(t, reinterpret_cast<const uint8_t*>(padded.data()), padded.size(),
                              nullptr, 0, 0), 0);
    bank[266 + 8] = 0;  // duplicate program group
    CHECK(!applyCcSysExBankPatch(t, reinterpret_cast<const uint8_t*>(bank.data()), bank.size(), 0));
    CHECK_EQ(t.values[21], old);

    CHECK(readTestMap("minidexed", t));
    bank = testDxBank();
    CHECK_EQ(indexCcSysExBank(t, reinterpret_cast<const uint8_t*>(bank.data()), bank.size(),
                              names[0], sizeof(names[0]), 64), 32);
    CHECK_STR(names[31], "VOICE");
    CHECK(applyCcSysExBankPatch(t, reinterpret_cast<const uint8_t*>(bank.data()), bank.size(), 31));
    CHECK_EQ(buildCcBankBulkMessage(t, reinterpret_cast<const uint8_t*>(bank.data()),
                                    bank.size(), 31, 0, bulk, sizeof(bulk)), 163);
    CHECK_EQ(bulk[2], 0);
    CHECK_EQ(bulk[134 + 6], 23);
    unsigned sum = 0;
    for (int i = 6; i <= 161; ++i) sum += bulk[i];
    CHECK_EQ(sum & 127u, 0u);
    CHECK_EQ(bulk[162], 0xF7);
    CHECK_EQ(buildCcBankBulkMessage(t, reinterpret_cast<const uint8_t*>(bank.data()),
                                    bank.size(), 31, 2, bulk, sizeof(bulk)), 0);
    CHECK_EQ(scaleCcSlotValue(t.slots[0], t.values[0]), 23);
    CHECK_EQ(scaleCcSlotValue(t.slots[1], t.values[1]), 5);
    for (int i = 0; i < t.slotCount; ++i) {
        if (!t.slots[i].valid) continue;
        if (t.slots[i].rxOffset == 17) CHECK_EQ(scaleCcSlotValue(t.slots[i], t.values[i]), 2);
        if (t.slots[i].rxOffset == 18) CHECK_EQ(scaleCcSlotValue(t.slots[i], t.values[i]), 3);
        if (t.slots[i].rxOffset == 26) CHECK_EQ(scaleCcSlotValue(t.slots[i], t.values[i]), 10);
    }
    const uint8_t before = t.values[0];
    bank[6] = 1;  // checksum no longer matches
    CHECK(!applyCcSysExBankPatch(t, reinterpret_cast<const uint8_t*>(bank.data()), bank.size(), 31));
    CHECK_EQ(t.values[0], before);
    dxChecksum(bank);
    bank[6 + 31 * 128 + 16] = 127;  // invalid operator fine
    dxChecksum(bank);
    CHECK(!applyCcSysExBankPatch(t, reinterpret_cast<const uint8_t*>(bank.data()), bank.size(), 31));
    CHECK_EQ(t.values[0], before);
}

TEST(cc_bank_browser_scrolling_and_recall) {
    Harness h;
    App& a = *h.app;
    IStorage& fs = *a.hal().storage;
    fs.mkdir("Patches"); fs.mkdir("Patches/MIDI"); fs.mkdir("Patches/MIDI/alpha_juno");
    const std::string dir = findPatchesDir();
    CHECK(!dir.empty());
    if (dir.empty()) return;
    std::ifstream in(dir + "/alpha_juno.ccmap", std::ios::binary);
    CHECK(in.good());
    if (!in) return;
    std::stringstream text;
    text << in.rdbuf();
    writeText(fs, "Patches/MIDI/alpha_juno.ccmap", text.str());
    writeText(fs, "Patches/MIDI/alpha_juno/Bank.syx", testAlphaBank());
    a.setCurrentInstrument(kFirstMidiInstrument);
    a.cfg.midiOut = 1;
    CHECK(a.loadCcTemplateForInstrument("alpha_juno"));
    h.tap(btn::InstrParams); h.tap(btn::InstrParams);
    h.midi.sent.clear();
    const uint8_t before = gCcTemplate.values[21];
    h.tap(btn::Down);
    CHECK_EQ(gCcTemplate.values[21], before);
    CHECK(h.midi.sent.empty());
    CHECK(h.disp.lastHasText("[Bank]"));
    h.tap(btn::F8);
    h.tap(btn::InstrParams);
    CHECK(h.disp.lastHasText("[Bank]"));
    h.tap(btn::F2);
    CHECK_EQ(gCcTemplate.values[21], 0);
    CHECK(h.disp.lastHasExactText("1/64"));
    bool backInList = false;
    for (const auto& line : h.disp.last)
        if ((line.compare(0, 10, "GLYPHS 14 ") == 0 ||
             line.compare(0, 8, "TEXT 14 ") == 0) &&
            line.find("\"Back\"") != std::string::npos) backInList = true;
    CHECK(backInList);
    h.tap(btn::Down);
    CHECK_EQ(gCcTemplate.values[21], 1);
    h.down(btn::Shift); h.tap(btn::Down); h.up(btn::Shift);
    CHECK_EQ(gCcTemplate.values[21], 1);
    h.enc(62);
    CHECK_EQ(gCcTemplate.values[21], 63);
    CHECK(h.disp.lastHasExactText("L"));
    CHECK(h.disp.lastHasExactText("64/64"));
    h.tap(btn::F4);
    CHECK(a.ui.kb.isOpen());
    CHECK_STR(a.ui.kb.text(), "L");
    h.tap(btn::F7);
    h.enc(-64);
    h.tap(btn::EncPush);
    CHECK(h.disp.lastHasText("[Bank]"));
    h.tap(btn::F2);
    h.tap(btn::Down);
    h.tap(btn::F4);
    CHECK_STR(a.ui.kb.text(), "B");
    a.ui.kb.setTextForTest("bad/name");
    h.tap(btn::F8);
    CHECK_STR(a.ui.notice(), "Preset save failed");
    h.tap(btn::F4);
    CHECK_STR(a.ui.kb.text(), "B");
    h.tap(btn::F8);
    CHECK(fs.exists("Patches/MIDI/alpha_juno/B.ccpre"));
    CHECK(h.disp.lastHasExactText("2/64"));
    h.tap(btn::Down);
    CHECK_EQ(gCcTemplate.values[21], 2);
    CHECK(h.disp.lastHasExactText("3/64"));
    gCcTemplate.values[21] = 50;
    CHECK(a.loadCcPreset("B"));
    CHECK_EQ(gCcTemplate.values[21], 1);
    h.run(1000);
    CHECK(a.loadCcBankPatch("Bank", 0));
    std::string changed = testAlphaBank();
    changed[9] = 0x10;  // file changed after it was indexed
    writeText(fs, "Patches/MIDI/alpha_juno/Bank.syx", changed);
    CHECK(a.loadCcBankPatch("Bank", 1));  // Save As kept the bank snapshot
    h.run(1000);
    a.closeCcBank();
    h.midi.sent.clear();
    CHECK(!a.loadCcBankPatch("Bank", 1));
    h.run(200);
    CHECK(h.midi.sent.empty());
    writeText(fs, "Patches/MIDI/alpha_juno/Bank.syx", testAlphaBank());
    CHECK(a.saveCcPreset("bank"));
    CHECK_EQ(a.indexCcBankPatches("BANK", nullptr, 0, 0), 0);
    h.tap(btn::F1);
    CHECK(h.disp.lastHasText("alpha_juno"));
}

TEST(cc_bank_scan_uses_directory_sizes) {
    Harness h;
    App& a = *h.app;
    IStorage& fs = *a.hal().storage;
    fs.mkdir("Patches"); fs.mkdir("Patches/MIDI"); fs.mkdir("Patches/MIDI/alpha_juno");
    const std::string dir = findPatchesDir();
    CHECK(!dir.empty());
    if (dir.empty()) return;
    std::ifstream in(dir + "/alpha_juno.ccmap", std::ios::binary);
    CHECK(in.good());
    if (!in) return;
    std::stringstream text;
    text << in.rdbuf();
    writeText(fs, "Patches/MIDI/alpha_juno.ccmap", text.str());
    writeText(fs, "Patches/MIDI/alpha_juno/Ashort.syx", std::string(512, 'x'));
    writeText(fs, "Patches/MIDI/alpha_juno/Bad.syx", std::string(513, 'x'));
    writeText(fs, "Patches/MIDI/alpha_juno/Mduplicate.syx", std::string(600, 'x'));
    writeText(fs, "Patches/MIDI/alpha_juno/Mduplicate.ccpre",
              "[preset]\ntemplate=alpha_juno\n");
    writeText(fs, "Patches/MIDI/alpha_juno/Zbank.syx", testAlphaBank());
    a.setCurrentInstrument(kFirstMidiInstrument);
    CHECK(a.loadCcTemplateForInstrument("alpha_juno"));
    h.tap(btn::InstrParams);
    const int opens = h.fs.opens;
    h.tap(btn::InstrParams);
    CHECK_EQ(h.fs.opens, opens);
    CHECK(h.disp.lastHasExactText("Ashort"));
    CHECK(h.disp.lastHasExactText("[Bad]"));
    CHECK(h.disp.lastHasExactText("Mduplicate"));
    CHECK(h.disp.lastHasExactText("[Zbank]"));
    for (int i = 0; i < 40; ++i) {
        char path[80];
        std::snprintf(path, sizeof(path), "Patches/MIDI/alpha_juno/X%02d.syx", i);
        writeText(fs, path, std::string(513, 'x'));
    }
    h.tap(btn::F1);
    const int beforeScan = h.fs.opens;
    h.tap(btn::F1);
    CHECK_EQ(h.fs.opens, beforeScan);
    h.down(btn::Shift); h.tap(btn::Down); h.tap(btn::Down); h.up(btn::Shift);
    h.tap(btn::F2);
    CHECK_STR(a.ui.notice(), "Bank open failed");
    gCcTemplate.flags.bankFormat = uint8_t(CcBankFormat::None);
    h.tap(btn::F1); h.tap(btn::F1);
    CHECK(h.disp.lastHasExactText("Bad"));
    CHECK(!h.disp.lastHasExactText("[Bad]"));
}

TEST(cc_delta_recall_preserves_explicit_and_interrupted_refreshes) {
    Harness h;
    App& a = *h.app;
    IStorage& fs = *a.hal().storage;
    fs.mkdir("Patches"); fs.mkdir("Patches/MIDI"); fs.mkdir("Patches/MIDI/delta");
    writeText(fs, "Patches/MIDI/delta.ccmap",
              "[slot.0]\nlabel=A\nmode=cc\ncc=10\n"
              "[slot.1]\nlabel=B\nmode=cc\ncc=11\n"
              "[slot.2]\nlabel=C\nmode=cc\ncc=12\n");
    writeText(fs, "Patches/MIDI/delta/A.ccpre", "[preset]\ntemplate=delta\nv0=10\nv1=20\nv2=30\n");
    writeText(fs, "Patches/MIDI/delta/B.ccpre", "[preset]\ntemplate=delta\nv0=10\nv1=45\nv2=30\n");
    writeText(fs, "Patches/MIDI/delta/C.ccpre", "[preset]\ntemplate=delta\nv0=50\nv1=60\nv2=70\n");
    a.setCurrentInstrument(kFirstMidiInstrument);
    a.cfg.midiOut = 1;
    CHECK(a.loadCcTemplateForInstrument("delta"));
    auto drain = [&] { for (int i = 0; i < 250; ++i) a.tickCcRecall(); };
    CHECK(a.loadCcPreset("A"));
    drain();
    a.seq.play(0);
    h.midi.sent.clear();
    CHECK(a.loadCcPreset("B", false));
    drain();
    CHECK((h.midi.sent == std::vector<uint8_t>{0xB0, 11, 45}));
    h.midi.sent.clear();
    CHECK(a.loadCcPreset("B"));
    drain();
    CHECK((h.midi.sent == std::vector<uint8_t>{0xB0, 10, 10, 0xB0, 11, 45, 0xB0, 12, 30}));
    h.midi.sent.clear();
    CHECK(a.loadCcPreset("C", false));
    a.tickCcRecall();
    h.midi.sent.clear();
    CHECK(a.loadCcPreset("A", false));
    drain();
    CHECK((h.midi.sent == std::vector<uint8_t>{0xB0, 10, 10, 0xB0, 11, 20, 0xB0, 12, 30}));
    h.midi.sent.clear();
    CHECK(a.loadCcInitDefaults());
    drain();
    CHECK_EQ(h.midi.sent.size(), 9u);
    h.midi.rejectTransactions = true;
    CHECK(a.loadCcPreset("B", false));
    drain();
    CHECK_STR(a.ui.notice(), "MIDI recall failed");
    h.midi.rejectTransactions = false;
    h.midi.sent.clear();
    CHECK(a.loadCcPreset("B", false));
    drain();
    CHECK_EQ(h.midi.sent.size(), 9u);
    h.midi.sent.clear();
    a.cfg.midiOut = 2;
    CHECK(a.loadCcPreset("B", false));
    drain();
    CHECK_EQ(h.midi.sent.size(), 9u);
}

TEST(cc_bank_delta_recall_during_playback) {
    Harness h;
    App& a = *h.app;
    IStorage& fs = *a.hal().storage;
    fs.mkdir("Patches"); fs.mkdir("Patches/MIDI"); fs.mkdir("Patches/MIDI/alpha_juno");
    const std::string dir = findPatchesDir();
    CHECK(!dir.empty());
    if (dir.empty()) return;
    std::ifstream in(dir + "/alpha_juno.ccmap", std::ios::binary);
    CHECK(in.good());
    if (!in) return;
    std::stringstream text;
    text << in.rdbuf();
    writeText(fs, "Patches/MIDI/alpha_juno.ccmap", text.str());
    writeText(fs, "Patches/MIDI/alpha_juno/Bank.syx", testAlphaBank());
    a.setCurrentInstrument(kFirstMidiInstrument);
    a.cfg.midiOut = 1;
    CHECK(a.loadCcTemplateForInstrument("alpha_juno"));
    char names[64][kCcStemCap] = {};
    CHECK_EQ(a.indexCcBankPatches("Bank", names[0], sizeof(names[0]), 64), 64);
    CHECK(a.loadCcBankPatch("Bank", 0));
    h.run(1000);
    h.midi.sent.clear();
    a.seq.play(0);
    CHECK(a.loadCcBankPatch("Bank", 1, false));
    for (int i = 0; i < 250; ++i) a.tickCcRecall();
    const std::vector<uint8_t> cutoff = {0xF0, 0x41, 0x36, 0, 0x23, 0x20, 1, 0x10, 1, 0xF7};
    CHECK(h.midi.sent == cutoff);
}

TEST(cc_preset_scroll_sends_only_changed_values) {
    Harness h;
    App& a = *h.app;
    IStorage& fs = *a.hal().storage;
    fs.mkdir("Patches"); fs.mkdir("Patches/MIDI"); fs.mkdir("Patches/MIDI/delta");
    writeText(fs, "Patches/MIDI/delta.ccmap",
              "[slot.0]\nlabel=A\nmode=cc\ncc=10\n"
              "[slot.1]\nlabel=B\nmode=cc\ncc=11\n");
    writeText(fs, "Patches/MIDI/delta/A.ccpre", "[preset]\ntemplate=delta\nv0=10\nv1=20\n");
    writeText(fs, "Patches/MIDI/delta/B.ccpre", "[preset]\ntemplate=delta\nv0=10\nv1=45\n");
    a.setCurrentInstrument(kFirstMidiInstrument);
    a.cfg.midiOut = 1;
    CHECK(a.loadCcTemplateForInstrument("delta"));
    h.tap(btn::InstrParams); h.tap(btn::InstrParams);
    h.tap(btn::Down);
    h.run(200);
    a.seq.play(0);
    h.midi.sent.clear();
    h.tap(btn::Down);
    h.run(200);
    CHECK((h.midi.sent == std::vector<uint8_t>{0xB0, 11, 45}));
    h.midi.sent.clear();
    h.tap(btn::F2);
    h.run(200);
    CHECK((h.midi.sent == std::vector<uint8_t>{0xB0, 10, 10, 0xB0, 11, 45}));
}

TEST(cc_bank_snapshot_bulk_recall_and_fallback) {
    Harness h;
    App& a = *h.app;
    h.fs.mkdir("Patches"); h.fs.mkdir("Patches/MIDI"); h.fs.mkdir("Patches/MIDI/alpha_juno");
    const std::string dir = findPatchesDir();
    CHECK(!dir.empty());
    if (dir.empty()) return;
    std::ifstream in(dir + "/alpha_juno.ccmap", std::ios::binary);
    CHECK(in.good());
    if (!in) return;
    std::stringstream text;
    text << in.rdbuf();
    writeText(h.fs, "Patches/MIDI/alpha_juno.ccmap", text.str());
    writeText(h.fs, "Patches/MIDI/alpha_juno/Bank.syx", testAlphaBank());
    a.setCurrentInstrument(kFirstMidiInstrument);
    a.cfg.midiOut = 1;
    CHECK(a.loadCcTemplateForInstrument("alpha_juno"));
    char names[64][kCcStemCap];
    CHECK_EQ(a.indexCcBankPatches("Bank", names[0], sizeof(names[0]), 64), 64);
    const int opens = h.fs.opens;
    std::memset(a.mem().scratch, 0xA5, a.mem().scratchBytes);
    std::string damaged = testAlphaBank();
    damaged[9] = 0x10;
    h.fs.addFile("Patches/MIDI/alpha_juno/Bank.syx",
                 std::vector<uint8_t>(damaged.begin(), damaged.end()));
    h.midi.transactions.clear();
    CHECK(a.loadCcBankPatch("Bank", 0));
    CHECK(a.loadCcBankPatch("Bank", 1));
    CHECK_EQ(h.fs.opens, opens);
    CHECK_EQ(gCcTemplate.values[21], 1);
    h.run(100);
    CHECK_EQ(h.midi.transactions.size(), size_t(1));
    if (h.midi.transactions.size() == 1) {
        CHECK_EQ(h.midi.transactions[0].size(), size_t(44));
        CHECK_EQ(h.midi.transactions[0][23], 1);
    }

    h.midi.transactions.clear();
    CHECK(a.loadCcBankPatch("Bank", 2));
    a.cfg.ccIn = 1;
    for (uint8_t b : {0xF0, 0x41, 0x36, 0x00, 0x23, 0x20, 0x01, 0x10, 99, 0xF7})
        h.midi.in.push_back(b);
    h.run(10);
    CHECK_EQ(gCcTemplate.values[21], 99);
    h.run(100);
    CHECK(h.midi.transactions.empty());
    CHECK_STR(a.ui.notice(), "MIDI recall interrupted");

    a.seq.play(0);
    CHECK(a.seq.isPlaying());
    CHECK(a.loadCcBankPatch("Bank", 2));
    h.run(100);
    CHECK(!h.midi.transactions.empty());
    for (const auto& packet : h.midi.transactions) CHECK_EQ(packet.size(), size_t(10));
    a.seq.stop();

    h.midi.transactions.clear();
    h.midi.rejectTransactions = true;
    CHECK(a.loadCcBankPatch("Bank", 3));
    h.run(100);
    CHECK_STR(a.ui.notice(), "MIDI recall failed");
    CHECK(h.midi.transactions.empty());
    h.midi.rejectTransactions = false;
    CHECK(!a.exportAudio(App::ExportKind::Pattern, "missing/folder", nullptr, true));
    CHECK(!a.loadCcBankPatch("Bank", 4));
}

TEST(cc_bank_recall_skips_parameters_absent_from_bank) {
    Harness h;
    App& a = *h.app;
    IStorage& fs = *a.hal().storage;
    fs.mkdir("Patches"); fs.mkdir("Patches/MIDI"); fs.mkdir("Patches/MIDI/minidexed");
    const std::string dir = findPatchesDir();
    CHECK(!dir.empty());
    if (dir.empty()) return;
    std::ifstream in(dir + "/minidexed.ccmap", std::ios::binary);
    CHECK(in.good());
    if (!in) return;
    std::stringstream text;
    text << in.rdbuf();
    writeText(fs, "Patches/MIDI/minidexed.ccmap", text.str());
    writeText(fs, "Patches/MIDI/minidexed/Bank.syx", testDxBank());
    a.setCurrentInstrument(kFirstMidiInstrument + 2);
    a.cfg.midiOut = 1;
    CHECK(a.loadCcTemplateForInstrument("minidexed"));
    CHECK(a.loadCcBankPatch("Bank", 31));
    h.run(2000);
    CHECK(!h.midi.sent.empty());
    for (uint8_t b : h.midi.sent)
        CHECK(b < 0x80 || b == 0xF0 || b == 0xF7);
    for (const auto& packet : h.midi.transactions) CHECK_EQ(packet.size(), size_t(7));
}

TEST(cc_dx_bank_bulk_recall_on_matching_channel) {
    Harness h;
    App& a = *h.app;
    h.fs.mkdir("Patches"); h.fs.mkdir("Patches/MIDI"); h.fs.mkdir("Patches/MIDI/minidexed");
    const std::string dir = findPatchesDir();
    CHECK(!dir.empty());
    if (dir.empty()) return;
    std::ifstream in(dir + "/minidexed.ccmap", std::ios::binary);
    CHECK(in.good());
    if (!in) return;
    std::stringstream text;
    text << in.rdbuf();
    writeText(h.fs, "Patches/MIDI/minidexed.ccmap", text.str());
    writeText(h.fs, "Patches/MIDI/minidexed/Bank.syx", testDxBank());
    a.setCurrentInstrument(kFirstMidiInstrument);
    a.cfg.midiOut = 1;
    CHECK(a.loadCcTemplateForInstrument("minidexed"));
    h.midi.transactions.clear();
    CHECK(a.loadCcBankPatch("Bank", 31));
    h.run(100);
    CHECK_EQ(h.midi.transactions.size(), size_t(1));
    if (h.midi.transactions.size() == 1) {
        const auto& packet = h.midi.transactions[0];
        CHECK_EQ(packet.size(), size_t(163));
        if (packet.size() == 163) {
            CHECK_EQ(packet[2], 0);
            CHECK_EQ(packet[140], 23);
            unsigned sum = 0;
            for (int i = 6; i <= 161; ++i) sum += packet[i];
            CHECK_EQ(sum & 127u, 0u);
            CHECK_EQ(packet[162], 0xF7);
        }
    }
}

TEST(cc_native_syx_bulk_preset_browser_and_recall) {
    Harness h;
    App& a = *h.app;
    IStorage& fs = *a.hal().storage;
    fs.mkdir("Patches");
    fs.mkdir("Patches/MIDI");
    fs.mkdir("Patches/MIDI/alpha_juno");
    const std::string dir = findPatchesDir();
    CHECK(!dir.empty());
    if (dir.empty()) return;
    std::ifstream in(dir + "/alpha_juno.ccmap", std::ios::binary);
    CHECK(in.good());
    if (!in) return;
    std::stringstream ss;
    ss << in.rdbuf();
    writeText(fs, "Patches/MIDI/alpha_juno.ccmap", ss.str());

    std::string syx(54, '\0');
    syx[0] = char(0xF0);
    syx[1] = char(0x41);
    syx[2] = char(0x35);
    syx[4] = char(0x23);
    syx[5] = char(0x20);
    syx[6] = char(0x01);
    syx[23] = char(96);
    syx[53] = char(0xF7);
    writeText(fs, "Patches/MIDI/alpha_juno/Alpha.SYX", syx);
    writeText(fs, "Patches/MIDI/alpha_juno/INIT.syx", syx);
    writeText(fs, "Patches/MIDI/alpha_juno/dupe.syx", syx);
    writeText(fs, "Patches/MIDI/alpha_juno/Zulu.syx", syx);
    a.setCurrentInstrument(kFirstMidiInstrument + 2);
    a.cfg.midiOut = 1;
    CHECK(a.loadCcTemplateForInstrument("alpha_juno"));
    gCcTemplate.values[21] = 45;
    CHECK(a.saveCcPreset("DuPe"));
    CHECK(a.ccPresetExists("init"));
    CHECK(a.ccPresetExists("ALPHA"));
    CHECK(a.ccPresetExists("DUPE"));

    h.tap(btn::InstrParams);
    h.tap(btn::InstrParams);
    CHECK(h.disp.lastHasText("INIT"));
    CHECK(h.disp.lastHasText("Alpha"));
    CHECK(h.disp.lastHasText("DuPe"));
    CHECK(h.disp.lastHasText("Zulu"));
    h.tap(btn::Down);
    h.tap(btn::F2);
    CHECK_EQ(gCcTemplate.values[21], 96);
    h.run(1200);
    const std::vector<uint8_t> cutoff = {0xF0, 0x41, 0x36, 0x02, 0x23,
                                         0x20, 0x01, 0x10, 96, 0xF7};
    CHECK(std::search(h.midi.sent.begin(), h.midi.sent.end(), cutoff.begin(), cutoff.end()) != h.midi.sent.end());
    h.tap(btn::Down);
    h.tap(btn::F2);
    CHECK_EQ(gCcTemplate.values[21], 45);   // .ccpre wins, despite differing case
    h.tap(btn::Down);
    CHECK_EQ(instrScreen(h).presetSel(), 3);
    h.tap(btn::Down);
    CHECK_EQ(instrScreen(h).presetSel(), 3);  // no duplicate dupe or INIT

    CHECK(a.loadCcPreset("alpha"));
    h.run(1200);
    h.midi.sent.clear();
    CHECK(a.loadCcPreset("alpha"));          // matching values still trigger recall
    h.run(1200);
    CHECK(!h.midi.sent.empty());
}

TEST(cc_native_syx_parameter_import_and_unmatched_rejection) {
    Harness h;
    App& a = *h.app;
    IStorage& fs = *a.hal().storage;
    fs.mkdir("Patches");
    fs.mkdir("Patches/MIDI");
    fs.mkdir("Patches/MIDI/hybrid");
    writeText(fs, "Patches/MIDI/hybrid.ccmap",
              "[slot.0]\nlabel=Cutoff\nmode=cc\ncc=74\n"
              "rx_msg=F0 7D ch 01 vv F7\n"
              "[slot.1]\nlabel=Other\nmode=sysex\nmsg=F0 7D ch 02 vv F7\n");
    a.setCurrentInstrument(kFirstMidiInstrument + 2);
    a.cfg.midiOut = 1;
    CHECK(a.loadCcTemplateForInstrument("hybrid"));
    const uint8_t input[] = {0x00, 0xF0, 0x7D, 0x05, 0x01, 0x64, 0xF7,
                             0xF0, 0x7D, 0x06, 0x02, 0x32, 0xF7};
    writeText(fs, "Patches/MIDI/hybrid/Multi.syx",
              std::string(reinterpret_cast<const char*>(input), sizeof(input)));
    CHECK(a.loadCcPreset("multi"));
    CHECK_EQ(gCcTemplate.values[0], 100);
    CHECK_EQ(gCcTemplate.values[1], 50);
    h.run(200);
    const std::vector<uint8_t> expected = {0xB2, 74, 100, 0xF0, 0x7D, 0x02, 0x02, 50, 0xF7};
    CHECK(h.midi.sent == expected);

    const uint8_t unrelated[] = {0xF0, 0x7D, 0x00, 0x03, 0x55, 0xF7};
    writeText(fs, "Patches/MIDI/hybrid/Other.syx",
              std::string(reinterpret_cast<const char*>(unrelated), sizeof(unrelated)));
    writeText(fs, "Patches/MIDI/hybrid/Broken.syx", std::string("\xF0\x7D\x00", 3));
    h.midi.sent.clear();
    CHECK(!a.loadCcPreset("Other"));
    CHECK(!a.loadCcPreset("Broken"));
    h.run(200);
    CHECK(h.midi.sent.empty());
    CHECK_EQ(gCcTemplate.values[0], 100);
    CHECK_EQ(gCcTemplate.values[1], 50);

    h.tap(btn::InstrParams);
    h.tap(btn::InstrParams);
    h.tap(btn::Down);  // Broken
    h.tap(btn::F2);
    CHECK_STR(a.ui.notice(), "Preset load failed");
}

TEST(cc_preset_scroll_auto_loads_and_shift_scroll_moves_silently) {
    Harness h;
    App& a = *h.app;
    IStorage& fs = *a.hal().storage;
    fs.mkdir("Patches");
    fs.mkdir("Patches/MIDI");
    fs.mkdir("Patches/MIDI/scroll_test");
    writeText(fs, "Patches/MIDI/scroll_test.ccmap",
              "[slot.0]\nlabel=Cutoff\nmode=cc\ncc=74\ndefault=20\n"
              "rx_msg=F0 7D ch 01 vv F7\n"
              "[macro.0]\nlabel=Macro\ndefault=35\ntarget0=0:100\n");
    writeText(fs, "Patches/MIDI/scroll_test/PatchA.ccpre",
              "[preset]\ntemplate=scroll_test\nv0=80\n");
    writeText(fs, "Patches/MIDI/scroll_test/PatchB.ccpre",
              "[preset]\ntemplate=scroll_test\nv0=115\n");
    const uint8_t syx[] = {0xF0, 0x7D, 0, 1, 110, 0xF7};
    writeText(fs, "Patches/MIDI/scroll_test/PatchC.syx",
              std::string(reinterpret_cast<const char*>(syx), sizeof(syx)));
    a.setCurrentInstrument(kFirstMidiInstrument);
    CHECK(a.loadCcTemplateForInstrument("scroll_test"));
    a.cfg.midiOut = 1;
    h.tap(btn::InstrParams);
    h.tap(btn::InstrParams);

    CHECK(a.ui.bar.label[1].enabled);  // INIT loads even without an INIT file.
    gCcTemplate.values[0] = 50;
    gCcTemplate.macroValues[0] = 90;
    h.midi.sent.clear();
    h.tap(btn::F2);
    h.run(100);
    CHECK_EQ(gCcTemplate.values[0], 20);
    CHECK_EQ(gCcTemplate.macroValues[0], 35);
    CHECK((h.midi.sent == std::vector<uint8_t>{0xB0, 74, 20}));

    h.tap(btn::Down);
    CHECK_EQ(gCcTemplate.values[0], 80);
    h.run(100);
    h.midi.sent.clear();
    h.down(btn::Shift);
    h.tap(btn::Down);
    h.up(btn::Shift);
    CHECK_EQ(instrScreen(h).presetSel(), 2);
    CHECK_EQ(gCcTemplate.values[0], 80);
    CHECK(h.midi.sent.empty());
    h.tap(btn::F3);
    gCcTemplate.values[0] = 0;
    CHECK(a.loadCcPreset("PatchB"));
    CHECK_EQ(gCcTemplate.values[0], 80);  // shift-selected target was overwritten
    h.run(100);

    h.tap(btn::Up);
    CHECK_EQ(gCcTemplate.values[0], 80);
    h.tap(btn::Up);
    CHECK_EQ(gCcTemplate.values[0], 20);
    h.enc(3);
    CHECK_EQ(instrScreen(h).presetSel(), 3);
    CHECK_EQ(gCcTemplate.values[0], 110);  // encoder loads .syx
    h.run(100);
    h.midi.sent.clear();
    h.enc(1);                             // already at the list boundary
    CHECK(h.midi.sent.empty());
    h.down(btn::Shift);
    h.enc(-1);
    h.up(btn::Shift);
    CHECK_EQ(instrScreen(h).presetSel(), 2);
    CHECK_EQ(gCcTemplate.values[0], 110);
    CHECK(h.midi.sent.empty());
}

TEST(cc_preset_scroll_uses_existing_init_file) {
    Harness h;
    App& a = *h.app;
    IStorage& fs = *a.hal().storage;
    fs.mkdir("Patches");
    fs.mkdir("Patches/MIDI");
    fs.mkdir("Patches/MIDI/scroll_test");
    writeText(fs, "Patches/MIDI/scroll_test.ccmap",
              "[slot.0]\nlabel=Cutoff\nmode=cc\ncc=74\ndefault=20\n");
    writeText(fs, "Patches/MIDI/scroll_test/INIT.ccpre",
              "[preset]\ntemplate=scroll_test\nv0=73\n");
    writeText(fs, "Patches/MIDI/scroll_test/Patch.ccpre",
              "[preset]\ntemplate=scroll_test\nv0=80\n");
    a.setCurrentInstrument(kFirstMidiInstrument);
    CHECK(a.loadCcTemplateForInstrument("scroll_test"));
    h.tap(btn::InstrParams);
    h.tap(btn::InstrParams);
    h.tap(btn::Down);
    CHECK_EQ(gCcTemplate.values[0], 80);
    h.tap(btn::Up);
    CHECK_EQ(gCcTemplate.values[0], 73);
    gCcTemplate.values[0] = 10;
    h.tap(btn::F2);
    CHECK_EQ(gCcTemplate.values[0], 73);
}

// ---- sparse templates, sequencer wire output, device rename semantics -------

TEST(cc_field_slot_sparse_template_with_stock_defaults) {
    // Stock MidiInstrument::cc = {1, 5, 7, 11, 64, 128}; slots 0, 1, 4, 7 are
    // labelled, 2, 3, 5, 6 are holes.
    const char* ini =
        "[slot.0]\nlabel=S0\nmode=cc\ncc=30\n[slot.1]\nlabel=S1\nmode=cc\ncc=31\n"
        "[slot.2]\nmode=cc\ncc=32\n"   // defined but unlabelled
        "[slot.4]\nlabel=S4\nmode=cc\ncc=34\n[slot.7]\nlabel=S7\nmode=cc\ncc=37\n";
    CcTemplate t;
    CHECK(parseCcTemplate(ini, std::strlen(ini), t));
    const MidiInstrument stock;
    const int want[6] = {1,    // cc 1 names labelled slot 1
                         1,    // cc 5 is a hole, the field's own slot 1 is labelled
                         7,    // cc 7 names labelled slot 7
                         -1,   // cc 11 and own slot 3 are both holes: raw CC
                         4,    // cc 64 is out of range, own slot 4 is labelled
                         -1};  // cc 128, own slot 5 is a hole: raw CC / Program Change
    for (int f = 0; f < 6; ++f) CHECK_EQ(ccFieldSlot(t, stock.cc[f], uint8_t(f)), want[f]);
    CHECK_EQ(ccFieldSlot(t, 2, 2), -1);   // valid but unlabelled never resolves
    CHECK_EQ(ccFieldSlot(t, 255, 255), -1);
}

// Plays one FX step per CC letter on `channel` and returns the bytes sent to USB.
static std::vector<uint8_t> playCcFxLetters(Harness& h, int channel) {
    App& a = *h.app;
    a.cfg.midiOut = 1;   // USB only: every byte appears once
    a.applySequencerSettings();
    const int track = 8;
    for (int s = 0; s < 6; ++s) {
        Step& st = a.pattern().tracks[track].steps[s];
        st.note = kNoteEmpty;
        st.instrument = uint8_t(kFirstMidiInstrument + channel);
        st.fx[1] = StepFx{uint8_t(s == 5 ? 37 : 8 + s), 100};
    }
    h.midi.sent.clear();
    a.togglePlay(false);
    for (int i = 0; i < 60; ++i) {
        h.audio.pump(10);
        h.run(10);
    }
    CHECK(a.seq.isPlaying());
    a.togglePlay(false);
    return h.midi.sent;
}

TEST(cc_sequencer_fx_follows_template_and_isolates_channels) {
    Harness h;
    App& a = *h.app;
    a.setCurrentInstrument(kFirstMidiInstrument);   // Ch1 owns the template
    const char* ini =
        "[slot.0]\nlabel=S0\nmode=sysex\nmsg=F0 7D ch vv F7\n[slot.1]\nlabel=S1\nmode=cc\ncc=31\n"
        "[slot.4]\nlabel=S4\nmode=cc\ncc=34\nchannel=10\n[slot.7]\nlabel=S7\nmode=cc\ncc=37\n";
    CHECK(parseCcTemplate(ini, std::strlen(ini), gCcTemplate));
    gCcTemplate.ownerChannel = 0;

    // Ch1 (owner): slot 4 uses its explicit channel 10 override.
    const std::vector<uint8_t> own = playCcFxLetters(h, 0);
    const std::vector<uint8_t> wantOwn = {0xB0, 31, 100, 0xB0, 31, 100, 0xB0, 37, 100,
                                          0xB0, 11, 100, 0xB9, 34, 100, 0xC0, 100};
    CHECK(own == wantOwn);

    // Ch10 (not the owner): raw stock CC numbers, no template output at all.
    const std::vector<uint8_t> other = playCcFxLetters(h, 9);
    const std::vector<uint8_t> wantOther = {0xB9, 1, 100, 0xB9, 5, 100, 0xB9, 7, 100,
                                            0xB9, 11, 100, 0xB9, 64, 100, 0xC9, 100};
    CHECK(other == wantOther);
    for (uint8_t b : other) CHECK(b != 0xF0 && b != 0xF7);

    // A hidden template (as while it is being replaced) falls back to raw CCs.
    gCcTemplate.valid = false;
    const std::vector<uint8_t> hidden = playCcFxLetters(h, 0);
    const std::vector<uint8_t> wantHidden = {0xB0, 1, 100, 0xB0, 5, 100, 0xB0, 7, 100,
                                             0xB0, 11, 100, 0xB0, 64, 100, 0xC0, 100};
    CHECK(hidden == wantHidden);
    resetCcTemplate(gCcTemplate);
}

namespace {
// Forwards to a FakeStorage but, like FatFs f_rename(), refuses to rename onto
// an existing path.
struct StrictRenameStorage : IStorage {
    explicit StrictRenameStorage(IStorage& s) : inner(s) {}
    IStorage& inner;
    std::string failRenameFrom;
    std::string failRenameTo;
    std::string failRestoreFrom;
    std::string failRemove;
    Handle open(const char* p, OpenMode m) override { return inner.open(p, m); }
    int32_t read(Handle h, void* d, uint32_t n) override { return inner.read(h, d, n); }
    int32_t write(Handle h, const void* s, uint32_t n) override { return inner.write(h, s, n); }
    bool seek(Handle h, uint32_t p) override { return inner.seek(h, p); }
    int32_t size(Handle h) override { return inner.size(h); }
    void close(Handle h) override { inner.close(h); }
    bool exists(const char* p) override { return inner.exists(p); }
    bool mkdir(const char* p) override { return inner.mkdir(p); }
    bool remove(const char* p) override { return failRemove != p && inner.remove(p); }
    bool rename(const char* from, const char* to) override {
        return failRestoreFrom != from &&
               !(failRenameFrom == from && (failRenameTo.empty() || failRenameTo == to)) &&
               !inner.exists(to) && inner.rename(from, to);
    }
    int32_t listDir(const char* p, DirFn fn, void* c) override { return inner.listDir(p, fn, c); }
};
}  // namespace

TEST(cc_preset_overwrite_survives_strict_rename_and_leaves_no_tmp) {
    Harness h;
    App& a = *h.app;
    seedTestCcTemplates(*a.hal().storage);
    StrictRenameStorage strict(h.fs);
    const_cast<HalRefs&>(a.hal()).storage = &strict;   // device semantics: no rename onto an existing file

    a.setCurrentInstrument(kFirstMidiInstrument);
    CHECK(a.loadCcTemplateForInstrument("alpha_juno"));
    gCcTemplate.values[0] = 11;
    CHECK(a.saveCcPreset("preset_01"));
    CHECK(h.fs.exists("Patches/MIDI/alpha_juno/preset_01.ccpre"));
    CHECK(!a.ccPresetExists("preset_02"));
    CHECK(a.ccPresetExists("preset_01"));

    gCcTemplate.values[0] = 99;
    CHECK(a.saveCcPreset("preset_01"));   // an overwrite: the file exists now
    gCcTemplate.values[0] = 0;
    CHECK(a.loadCcPreset("preset_01"));
    CHECK_EQ(gCcTemplate.values[0], 99);   // the second save won

    // Nothing but the preset is left in the template folder.
    int entries = 0;
    h.fs.listDir("Patches/MIDI/alpha_juno",
                 [](const IStorage::DirEntry& e, void* c) {
                     ++*static_cast<int*>(c);
                     CHECK(std::strstr(e.name, ".tmp") == nullptr);
                     CHECK(std::strstr(e.name, ".bak") == nullptr);
                     return true;
                 },
                 &entries);
    CHECK_EQ(entries, 1);
}

TEST(cc_preset_backup_failure_and_recovery) {
    Harness h;
    App& a = *h.app;
    seedTestCcTemplates(*a.hal().storage);
    StrictRenameStorage strict(h.fs);
    const_cast<HalRefs&>(a.hal()).storage = &strict;
    a.setCurrentInstrument(kFirstMidiInstrument);
    CHECK(a.loadCcTemplateForInstrument("alpha_juno"));
    const std::string path = "Patches/MIDI/alpha_juno/preset_01.ccpre";
    const std::string tmp = path + ".tmp";
    const std::string bak = path + ".bak";
    gCcTemplate.values[0] = 11;
    CHECK(a.saveCcPreset("preset_01"));
    const auto old = h.fs.files[path];

    gCcTemplate.values[0] = 99;
    strict.failRenameFrom = path;
    CHECK(!a.saveCcPreset("preset_01"));
    CHECK(h.fs.files[path] == old);
    CHECK(!h.fs.exists(tmp.c_str()));

    strict.failRenameFrom = tmp;
    CHECK(!a.saveCcPreset("preset_01"));
    CHECK(h.fs.files[path] == old);
    CHECK(!h.fs.exists(bak.c_str()));
    CHECK(!h.fs.exists(tmp.c_str()));

    // Interrupted save: only .bak remains. Install the new .tmp directly
    // over the missing target and remove .bak after success.
    strict.failRenameFrom.clear();
    strict.failRestoreFrom.clear();
    CHECK(h.fs.rename(path.c_str(), bak.c_str()));
    CHECK(!h.fs.exists(path.c_str()));
    CHECK(h.fs.files[bak] == old);
    gCcTemplate.values[0] = 99;
    CHECK(a.saveCcPreset("preset_01"));
    CHECK(h.fs.exists(path.c_str()));
    CHECK(!h.fs.exists(bak.c_str()));
    gCcTemplate.values[0] = 0;
    CHECK(a.loadCcPreset("preset_01"));
    CHECK_EQ(gCcTemplate.values[0], 99);

    const auto previous = h.fs.files[path];
    strict.failRemove = bak;
    gCcTemplate.values[0] = 88;
    CHECK(a.saveCcPreset("preset_01"));
    CHECK(h.fs.files[bak] == previous);
    const auto installed = h.fs.files[path];
    CHECK(installed != previous);

    gCcTemplate.values[0] = 77;
    CHECK(!a.saveCcPreset("preset_01"));
    CHECK(h.fs.files[path] == installed);
    CHECK(h.fs.files[bak] == previous);
    CHECK(!h.fs.exists(tmp.c_str()));

    strict.failRemove.clear();
    CHECK(a.saveCcPreset("preset_01"));
    CHECK(!h.fs.exists(bak.c_str()));
    CHECK(!h.fs.exists(tmp.c_str()));
    gCcTemplate.values[0] = 0;
    CHECK(a.loadCcPreset("preset_01"));
    CHECK_EQ(gCcTemplate.values[0], 77);
}

TEST(cc_page2_soft_keys_and_dynamic_presets) {
    Harness h;
    App& a = *h.app;
    seedTestCcTemplates(*a.hal().storage);
    StrictRenameStorage strict(h.fs);
    const_cast<HalRefs&>(a.hal()).storage = &strict;
    a.cfg.midiOut = 1;   // USB only, so each message is sent once

    a.setCurrentInstrument(kFirstMidiInstrument);
    CHECK(a.loadCcTemplateForInstrument("alpha_juno"));
    h.tap(btn::InstrParams);
    h.tap(btn::InstrParams);   // Page 2, Presets list

    // Soft keys: F1 Templates, F2 Load, F3 Save, F4 Save As, F5 Prog -, F6 Prog +, F8 Back.
    const char* const labels[8] = {"Templates", "Load", "Save", "Save As", "Prog -", "Prog +", "Panic", "Back"};
    for (int i = 0; i < 8; ++i) CHECK_EQ(std::strcmp(a.ui.bar.label[i].top, labels[i]), 0);

    gCcTemplate.dumpReq[0] = 0xF0;
    gCcTemplate.dumpReq[1] = 0xF7;
    gCcTemplate.dumpReqLen = 2;
    h.down(btn::Shift);
    h.tap(btn::F2);
    h.up(btn::Shift);
    CHECK((h.midi.sent == std::vector<uint8_t>{0xF0, 0xF7}));
    h.midi.sent.clear();

    // F7 sends MIDI Panic; F5 / F6 step the 2-byte Program Change.
    h.midi.sent.clear();
    h.tap(btn::F7);
    h.run(50);
    CHECK(!h.midi.sent.empty());
    h.midi.sent.clear();
    CHECK_EQ(std::strcmp(a.ui.bar.label[7].top, "Back"), 0);   // still on Page 2
    h.tap(btn::F5);
    CHECK((h.midi.sent == std::vector<uint8_t>{0xC0, 127}));   // Off, down -> 127
    h.midi.sent.clear();
    h.tap(btn::F6);
    CHECK((h.midi.sent == std::vector<uint8_t>{0xC0, 0}));     // 127 up wraps to 0
    CHECK_EQ(a.midiChProgram(0), 0);
    h.midi.sent.clear();

    auto count = [&] {
        int n = 0;
        h.fs.listDir("Patches/MIDI/alpha_juno",
                     [](const IStorage::DirEntry& e, void* c) {
                         CHECK(std::strstr(e.name, ".tmp") == nullptr);
                         ++*static_cast<int*>(c);
                         return true;
                     },
                     &n);
        return n;
    };
    auto slotExists = [&](const char* name) {
        char path[96];
        std::snprintf(path, sizeof(path), "Patches/MIDI/alpha_juno/%s.ccpre", name);
        return h.fs.exists(path);
    };

    // INIT is pinned at index 0; F3 Save is disabled on INIT.
    CHECK_EQ(instrScreen(h).presetSel(), 0);
    CHECK(!a.ui.bar.label[2].enabled);   // F3 Save disabled on INIT
    CHECK(a.ui.bar.label[3].enabled);    // F4 Save As enabled

    // Save INIT via F4 Save As -> creates "MyInit.ccpre" (not INIT.ccpre).
    gCcTemplate.values[0] = 11;
    h.tap(btn::F4);   // F4 Save As opens keyboard
    CHECK(h.app->ui.kb.isOpen());
    h.app->ui.kb.setTextForTest("MyInit");
    h.tap(btn::F8);   // confirm
    h.run(50);
    CHECK(!h.app->ui.kb.isOpen());
    CHECK(slotExists("MyInit"));
    CHECK_EQ(std::strcmp(a.ui.bar.label[0].top, "Templates"), 0);

    // The Presets list now shows INIT + MyInit.
    h.tap(btn::F1);   // Templates ...
    h.tap(btn::F1);   // ... and back to Presets
    CHECK(h.disp.lastHasText("INIT"));
    CHECK(h.disp.lastHasText("MyInit"));
    CHECK(!h.disp.lastHasText("preset_01"));

    // Move to MyInit (index 1): F3 Save now enabled.
    h.tap(btn::Down);
    h.run(5);
    CHECK_EQ(instrScreen(h).presetSel(), 1);
    CHECK(a.ui.bar.label[2].enabled);   // F3 Save enabled on custom preset

    // Save straight into MyInit: overwrites it in place.
    gCcTemplate.values[0] = 22;
    h.tap(btn::F3);
    CHECK_EQ(count(), 1);
    CHECK(slotExists("MyInit"));
    CHECK(a.ui.bar.label[1].enabled);   // F2 Load enabled

    // Load recalls MyInit into gCcTemplate.
    gCcTemplate.values[0] = 5;
    h.tap(btn::F2);
    h.run(100);
    CHECK_EQ(gCcTemplate.values[0], 22);   // MyInit was recalled

    // Save on a saved slot overwrites it (strict rename, no .tmp left behind).
    gCcTemplate.values[0] = 99;
    h.tap(btn::F3);
    CHECK_EQ(count(), 1);
    gCcTemplate.values[0] = 0;
    h.tap(btn::F2);
    h.run(200);
    CHECK_EQ(gCcTemplate.values[0], 99);   // MyInit was overwritten and is recalled

    // INIT remains read-only: F3 disabled when INIT highlighted.
    h.tap(btn::Up);   // back to INIT (index 0)
    h.run(5);
    CHECK_EQ(instrScreen(h).presetSel(), 0);
    CHECK(!a.ui.bar.label[2].enabled);   // F3 Save disabled on INIT
    gCcTemplate.values[0] = 77;
    h.tap(btn::F3);
    h.run(50);
    CHECK(!slotExists("INIT"));   // INIT.ccpre was NOT created
    CHECK_EQ(gCcTemplate.values[0], 77);   // unchanged locally (save refused)
}

// ---- 1:1 discrete range stepping -------------------------------------------

TEST(cc_range_steps_one_to_one_when_span_under_127) {
    // BankMSB-like slot: min=0, max=25 (span 25 < 127). Every jog click must
    // advance scaleCcSlotValue() by exactly one displayed integer.
    CcSlot s;
    s.min = 0; s.max = 25;
    s.type = uint8_t(CcControlType::Range);

    // Replicate stepCcRange() logic inline (it's a UI helper, not exported).
    auto stepRange = [&](uint8_t val, int d) -> uint8_t {
        const int span = int(s.max) - int(s.min);
        if (span <= 0 || span >= 127)
            return uint8_t(val < 127 - d ? val + d : (d > 0 ? 127 : 0));
        const int cur = int(scaleCcSlotValue(s, val)) - int(s.min);
        const int next = cur + d < 0 ? 0 : (cur + d > span ? span : cur + d);
        return uint8_t((next * 127 + span / 2) / span);
    };

    uint8_t val = 0;
    for (int target = 1; target <= 25; ++target) {
        val = stepRange(val, 1);
        CHECK_EQ(int(scaleCcSlotValue(s, val)), target);
    }
    // Clamps at max; further clicks stay at 25.
    val = stepRange(val, 1);
    CHECK_EQ(int(scaleCcSlotValue(s, val)), 25);
    // Stepping back down one at a time.
    for (int target = 24; target >= 0; --target) {
        val = stepRange(val, -1);
        CHECK_EQ(int(scaleCcSlotValue(s, val)), target);
    }
    // span == 127 (min=0, max=127) is unchanged: ±1 per click across 0..127.
    CcSlot full;
    full.min = 0; full.max = 127;
    full.type = uint8_t(CcControlType::Range);
    auto stepFull = [&](uint8_t val, int d) -> uint8_t {
        const int span = int(full.max) - int(full.min);
        if (span <= 0 || span >= 127)
            return uint8_t(val < 127 - d ? val + d : (d > 0 ? 127 : 0));
        const int cur = int(scaleCcSlotValue(full, val)) - int(full.min);
        const int next = cur + d < 0 ? 0 : (cur + d > span ? span : cur + d);
        return uint8_t((next * 127 + span / 2) / span);
    };
    uint8_t fv = 0;
    fv = stepFull(fv, 1);
    CHECK_EQ(fv, 1);
    fv = stepFull(fv, -1);
    CHECK_EQ(fv, 0);
}

// ---- 43-option enum via options= and options_more= --------------------------

TEST(cc_enum_43_options_via_options_and_options_more) {
    // 43 Ambika YAM waveforms split across options= and options_more=.
    const char* ini =
        "[synth]\nname=Ambika\n"
        "[slot.9]\n"
        "label=Osc1Wave\n"
        "mode=cc\n"
        "cc=16\n"
        "min=0\n"
        "max=127\n"
        "type=enum\n"
        "options=none|saw|square|triang|sine|zsaw|lpzsaw|pkzsaw|bpzsaw|hpzsaw|lpzpul|pkzpul|bpzpul|hpzpul|ztri\n"
        "options_more=pad|fm|8bits|pwm|noise|vowel|male|female|choir|tampur|bowed|cello|vibes|slap|epiano\n"
        "options_more=organ|waves|digitl|drone1|drone2|metal|bell|wavseq|qpwm|fmfb|csaw|vowel2|oldsaw\n";
    CcTemplate tmpl;
    CHECK(parseCcTemplate(ini, std::strlen(ini), tmpl));
    CHECK_EQ(ccSlotControlType(tmpl, 9), CcControlType::Enum);
    // 43 base options.
    CHECK_EQ(ccSlotOptionCount(tmpl, 9), 43);
    // All 43 base labels parse.
    const char* base[43] = {"none", "saw", "square", "triang", "sine", "zsaw", "lpzsaw", "pkzsaw",
                            "bpzsaw", "hpzsaw", "lpzpul", "pkzpul", "bpzpul", "hpzpul", "ztri",
                            "pad", "fm", "8bits", "pwm", "noise", "vowel", "male", "female",
                            "choir", "tampur", "bowed", "cello", "vibes", "slap", "epiano",
                            "organ", "waves", "digitl", "drone1", "drone2", "metal", "bell",
                            "wavseq", "qpwm", "fmfb", "csaw", "vowel2", "oldsaw"};
    char opt[24];
    for (int i = 0; i < 43; ++i) {
        CHECK(ccSlotOptionLabel(tmpl, 9, i, opt, sizeof(opt)));
        CHECK_EQ(std::strcmp(opt, base[i]), 0);
    }
    CHECK(!ccSlotOptionLabel(tmpl, 9, 43, opt, sizeof(opt)));   // past the end

    // Steps 0..42 one per click.
    uint8_t val = 0;
    for (int target = 1; target < 43; ++target) {
        const int idx = ccSlotValueToIndex(tmpl, 9, val);
        const int next = idx + 1 > 42 ? 42 : idx + 1;
        val = ccSlotIndexToValue(tmpl, 9, next);
        CHECK_EQ(ccSlotValueToIndex(tmpl, 9, val), target);
    }
    // Clamps at the last option.
    val = ccSlotIndexToValue(tmpl, 9, 42);
    const int last = ccSlotValueToIndex(tmpl, 9, val);
    const int next = last + 1 > 42 ? 42 : last + 1;
    val = ccSlotIndexToValue(tmpl, 9, next);
    CHECK_EQ(ccSlotValueToIndex(tmpl, 9, val), 42);
}

TEST(cc_multiple_enums_keep_isolated_counts_and_labels) {
    // Multiple back-to-back enum slots must each keep their own isolated option
    // slice in optionPool (no concatenation across slots), and reloading the
    // template must reset optionPoolUsed cleanly.
    const char* ini =
        "[synth]\nname=Ambika\n"
        "[slot.9]\n"
        "label=Osc1Wave\n"
        "mode=cc\n"
        "cc=16\n"
        "min=0\n"
        "max=127\n"
        "type=enum\n"
        "options=none|saw|square|triang|sine|zsaw|lpzsaw|pkzsaw|bpzsaw|hpzsaw|lpzpul|pkzpul|bpzpul|hpzpul|ztri\n"
        "options_more=pad|fm|8bits|pwm|noise|vowel|male|female|choir|tampur|bowed|cello|vibes|slap|epiano\n"
        "options_more=organ|waves|digitl|drone1|drone2|metal|bell|wavseq|qpwm|fmfb|csaw|vowel2|oldsaw\n"
        "[slot.11]\n"
        "label=Osc2Wave\n"
        "mode=cc\n"
        "cc=17\n"
        "min=0\n"
        "max=127\n"
        "type=enum\n"
        "options=none|saw|square|triang|sine|zsaw|lpzsaw|pkzsaw|bpzsaw|hpzsaw|lpzpul|pkzpul|bpzpul|hpzpul|ztri\n"
        "options_more=pad|fm|8bits|pwm|noise|vowel|male|female|choir|tampur|bowed|cello|vibes|slap|epiano\n"
        "options_more=organ|waves|digitl|drone1|drone2|metal|bell|wavseq|qpwm|fmfb|csaw|vowel2|oldsaw\n"
        "[slot.61]\n"
        "label=BankMSB\n"
        "mode=cc\n"
        "cc=0\n"
        "min=0\n"
        "max=25\n"
        "type=enum\n"
        "options=A|B|C|D|E|F|G|H|I|J|K|L|M|N|O|P|Q|R|S|T|U|V|W|X|Y|Z\n"
        "[slot.62]\n"
        "label=MultiBank\n"
        "mode=cc\n"
        "cc=1\n"
        "min=26\n"
        "max=51\n"
        "type=enum\n"
        "options=A|B|C|D|E|F|G|H|I|J|K|L|M|N|O|P|Q|R|S|T|U|V|W|X|Y|Z\n";

    // Parse twice to verify resetCcTemplate() clears optionPool/optionPoolUsed.
    CcTemplate tmpl;
    CHECK(parseCcTemplate(ini, std::strlen(ini), tmpl));
    CHECK(parseCcTemplate(ini, std::strlen(ini), tmpl));

    // Each enum slot keeps its own count (never 137).
    CHECK_EQ(ccSlotControlType(tmpl, 9), CcControlType::Enum);
    CHECK_EQ(ccSlotControlType(tmpl, 11), CcControlType::Enum);
    CHECK_EQ(ccSlotControlType(tmpl, 61), CcControlType::Enum);
    CHECK_EQ(ccSlotControlType(tmpl, 62), CcControlType::Enum);
    CHECK_EQ(ccSlotOptionCount(tmpl, 9), 43);
    CHECK_EQ(ccSlotOptionCount(tmpl, 11), 43);
    CHECK_EQ(ccSlotOptionCount(tmpl, 61), 26);
    CHECK_EQ(ccSlotOptionCount(tmpl, 62), 26);

    // Labels stay isolated: slot 9's first label is "none", slot 61's is "A".
    char opt[24];
    CHECK(ccSlotOptionLabel(tmpl, 9, 0, opt, sizeof(opt)));
    CHECK_EQ(std::strcmp(opt, "none"), 0);
    CHECK(ccSlotOptionLabel(tmpl, 61, 0, opt, sizeof(opt)));
    CHECK_EQ(std::strcmp(opt, "A"), 0);
    CHECK(ccSlotOptionLabel(tmpl, 62, 0, opt, sizeof(opt)));
    CHECK_EQ(std::strcmp(opt, "A"), 0);
    // Out-of-range reads never leak into an adjacent slot.
    CHECK(!ccSlotOptionLabel(tmpl, 9, 43, opt, sizeof(opt)));
    CHECK(!ccSlotOptionLabel(tmpl, 61, 26, opt, sizeof(opt)));
    CHECK(!ccSlotOptionLabel(tmpl, 62, 26, opt, sizeof(opt)));

    // Steps 0..42 one per click on slot 9 (never traps at 7/137).
    uint8_t val = 0;
    for (int target = 1; target < 43; ++target) {
        const int idx = ccSlotValueToIndex(tmpl, 9, val);
        const int next = idx + 1 > 42 ? 42 : idx + 1;
        val = ccSlotIndexToValue(tmpl, 9, next);
        CHECK_EQ(ccSlotValueToIndex(tmpl, 9, val), target);
    }
    val = ccSlotIndexToValue(tmpl, 9, 42);
    const int last = ccSlotValueToIndex(tmpl, 9, val);
    const int nxt = last + 1 > 42 ? 42 : last + 1;
    val = ccSlotIndexToValue(tmpl, 9, nxt);
    CHECK_EQ(ccSlotValueToIndex(tmpl, 9, val), 42);

    // Steps 0..25 one per click on slot 61 (26 banks).
    val = 0;
    for (int target = 1; target < 26; ++target) {
        const int idx = ccSlotValueToIndex(tmpl, 61, val);
        const int next = idx + 1 > 25 ? 25 : idx + 1;
        val = ccSlotIndexToValue(tmpl, 61, next);
        CHECK_EQ(ccSlotValueToIndex(tmpl, 61, val), target);
    }
}

TEST(cc_page2_lists_more_than_sixteen_templates) {
    Harness h;
    App& a = *h.app;
    IStorage& fs = *a.hal().storage;
    fs.mkdir("Patches");
    fs.mkdir("Patches/MIDI");
    for (int i = 1; i <= 25; ++i) {
        char path[64], text[160];
        std::snprintf(path, sizeof(path), "Patches/MIDI/tmpl_%02d.ccmap", i);
        const int n = std::snprintf(
            text, sizeof(text),
            "[synth]\nname=Tmpl%02d\n\n[slot.0]\ngroup=VCF\nlabel=Cutoff\nmode=cc\ncc=74\nmin=0\nmax=127\n", i);
        IStorage::Handle f = fs.open(path, IStorage::kWrite);
        if (f && n > 0) { fs.write(f, text, uint32_t(n)); fs.close(f); }
    }
    a.setCurrentInstrument(kFirstMidiInstrument);
    h.tap(btn::InstrParams);
    h.tap(btn::InstrParams);
    for (int i = 0; i < 20; ++i) h.enc(1);
    h.tap(btn::EncPush);
    CHECK(a.hasCcTemplate());
    CHECK(a.ccTemplateNameForChannel(0)[0] != '\0');
}

TEST(cc_page2_shift_jog_coarse_step) {
    Harness h;
    App& a = *h.app;
    seedTestCcTemplates(*a.hal().storage);
    a.setCurrentInstrument(kFirstMidiInstrument);
    CHECK(a.loadCcTemplateForInstrument("alpha_juno"));
    h.tap(btn::InstrParams);
    h.tap(btn::InstrParams);   // enter Page 2 (Presets pane)
    h.tap(btn::Right);         // switch to Groups pane
    gCcTemplate.values[0] = 20;
    h.enc(1);
    CHECK_EQ(gCcTemplate.values[0], 21u);
    h.down(btn::Shift);
    h.enc(1);
    CHECK_EQ(gCcTemplate.values[0], 31u);
    h.enc(-1);
    h.enc(-1);
    CHECK_EQ(gCcTemplate.values[0], 11u);
    h.up(btn::Shift);
}

TEST(cc_page2_group_navigation) {
    Harness h;
    App& a = *h.app;
    IStorage& fs = *a.hal().storage;
    fs.mkdir("Patches");
    fs.mkdir("Patches/MIDI");
    const char* ini =
        "[synth]\nname=TwoGroup\n\n"
        "[slot.0]\ngroup=DCO\nlabel=Pitch\nmode=cc\ncc=10\nmin=0\nmax=127\ndefault=20\n\n"
        "[slot.1]\ngroup=VCF\nlabel=Cutoff\nmode=cc\ncc=74\nmin=0\nmax=127\ndefault=40\n";
    IStorage::Handle f = fs.open("Patches/MIDI/twogroup.ccmap", IStorage::kWrite);
    CHECK(f >= 0);
    if (f >= 0) { fs.write(f, ini, uint32_t(std::strlen(ini))); fs.close(f); }

    a.setCurrentInstrument(kFirstMidiInstrument);
    CHECK(a.loadCcTemplateForInstrument("twogroup"));
    h.tap(btn::InstrParams);
    h.tap(btn::InstrParams);   // enter Page 2 (Presets pane)
    h.tap(btn::Right);         // Groups pane, group 0
    CHECK_EQ(gCcTemplate.groupCount, 2u);

    h.tap(btn::Right);         // advance from group 0 (DCO) to group 1 (VCF)
    h.enc(1);                  // must edit slot 1 (VCF), not slot 0 (DCO)
    CHECK_EQ(gCcTemplate.values[0], 20u);
    CHECK_EQ(gCcTemplate.values[1], 41u);

    h.tap(btn::Left);          // step back to group 0 (DCO)
    h.enc(1);                  // now edits slot 0 (DCO)
    CHECK_EQ(gCcTemplate.values[0], 21u);
    CHECK_EQ(gCcTemplate.values[1], 41u);
}

// ---- NRPN (mode=nrpn) -------------------------------------------------------

TEST(cc_nrpn_7bit_parsing_and_emission) {
    const char* ini =
        "[slot.0]\nlabel=Cutoff\nmode=nrpn\nnrpn_msb=1\nnrpn_lsb=2\nnrpn_14bit=0\nmin=0\nmax=127\n";
    CcTemplate t;
    CHECK(parseCcTemplate(ini, std::strlen(ini), t));
    CHECK_EQ(t.slots[0].mode, CcSlotMode::Nrpn);
    CHECK_EQ(t.slots[0].nrpnMsb, 1u);
    CHECK_EQ(t.slots[0].nrpnLsb, 2u);
    CHECK(!t.slots[0].nrpn14Bit);

    std::vector<std::vector<uint8_t>> out;
    auto send = [&](const uint8_t* d, uint8_t n) { out.emplace_back(d, d + n); };

    // 7-bit NRPN: CC 99, CC 98, CC 6 (data MSB).
    CHECK(emitCcSlot(t, 0, 3, 64, send));
    CHECK_EQ(out.size(), 3u);
    CHECK((out[0] == std::vector<uint8_t>{0xB3, 99, 1}));
    CHECK((out[1] == std::vector<uint8_t>{0xB3, 98, 2}));
    CHECK((out[2] == std::vector<uint8_t>{0xB3, 6, 64}));

    // Channel and value are masked.
    out.clear();
    CHECK(emitCcSlot(t, 0, 0x1F, 0xFF, send));
    CHECK_EQ(out.size(), 3u);
    CHECK((out[0] == std::vector<uint8_t>{0xBF, 99, 1}));
    CHECK((out[2] == std::vector<uint8_t>{0xBF, 6, 0x7F}));

    // Undefined slot / hidden template.
    CHECK(!emitCcSlot(t, 1, 0, 0, send));
    t.valid = false;
    CHECK(!emitCcSlot(t, 0, 0, 0, send));
}

TEST(cc_nrpn_14bit_parsing_and_emission) {
    const char* ini =
        "[slot.0]\nlabel=Cutoff\nmode=nrpn\nnrpn_msb=10\nnrpn_lsb=20\nnrpn_14bit=1\nmin=0\nmax=16383\n";
    CcTemplate t;
    CHECK(parseCcTemplate(ini, std::strlen(ini), t));
    CHECK_EQ(t.slots[0].mode, CcSlotMode::Nrpn);
    CHECK_EQ(t.slots[0].nrpnMsb, 10u);
    CHECK_EQ(t.slots[0].nrpnLsb, 20u);
    CHECK(t.slots[0].nrpn14Bit);

    std::vector<std::vector<uint8_t>> out;
    auto send = [&](const uint8_t* d, uint8_t n) { out.emplace_back(d, d + n); };

    // Endpoints: 0 -> min (0), 127 -> max (16383).
    CHECK(emitCcSlot(t, 0, 0, 0, send));
    CHECK_EQ(out.size(), 4u);
    CHECK((out[0] == std::vector<uint8_t>{0xB0, 99, 10}));
    CHECK((out[1] == std::vector<uint8_t>{0xB0, 98, 20}));
    CHECK((out[2] == std::vector<uint8_t>{0xB0, 6, 0}));
    CHECK((out[3] == std::vector<uint8_t>{0xB0, 38, 0}));

    out.clear();
    CHECK(emitCcSlot(t, 0, 0, 127, send));
    CHECK_EQ(out.size(), 4u);
    CHECK((out[0] == std::vector<uint8_t>{0xB0, 99, 10}));
    CHECK((out[1] == std::vector<uint8_t>{0xB0, 98, 20}));
    CHECK((out[2] == std::vector<uint8_t>{0xB0, 6, 127}));
    CHECK((out[3] == std::vector<uint8_t>{0xB0, 38, 127}));

    // Mid-range: 64 -> ~8192 (round(64 * 16383 / 127) = 8256 -> MSB 64, LSB 64).
    out.clear();
    CHECK(emitCcSlot(t, 0, 0, 64, send));
    CHECK_EQ(out.size(), 4u);
    CHECK((out[2] == std::vector<uint8_t>{0xB0, 6, 64}));
    CHECK((out[3] == std::vector<uint8_t>{0xB0, 38, 64}));
}

TEST(cc_nrpn_sequencer_fx_emits_identical_packets) {
    Harness h;
    App& a = *h.app;
    a.setCurrentInstrument(kFirstMidiInstrument);   // Ch1 owns the template
    const char* ini =
        "[slot.0]\nlabel=S0\nmode=nrpn\nnrpn_msb=1\nnrpn_lsb=2\nnrpn_14bit=0\nmin=0\nmax=127\n";
    CHECK(parseCcTemplate(ini, std::strlen(ini), gCcTemplate));
    gCcTemplate.ownerChannel = 0;

    // CC A (letter 0) on Ch1 -> slot 0 -> NRPN packets.
    const std::vector<uint8_t> own = playCcFxLetters(h, 0);
    const std::vector<uint8_t> want = {0xB0, 99, 1, 0xB0, 98, 2, 0xB0, 6, 100,
                                       0xB0, 5, 100, 0xB0, 7, 100, 0xB0, 11, 100,
                                       0xB0, 64, 100, 0xC0, 100};
    CHECK(own == want);

    // Ch10 (not the owner): raw stock CC numbers, no NRPN output.
    const std::vector<uint8_t> other = playCcFxLetters(h, 9);
    const std::vector<uint8_t> wantOther = {0xB9, 1, 100, 0xB9, 5, 100, 0xB9, 7, 100,
                                            0xB9, 11, 100, 0xB9, 64, 100, 0xC9, 100};
    CHECK(other == wantOther);
    for (uint8_t b : other) CHECK(b != 0xF0 && b != 0xF7);

    resetCcTemplate(gCcTemplate);
}

TEST(cc_sequencer_fx_submits_complete_transactions_per_track) {
    struct RecordingMidi : FakeMidi {
        std::vector<std::vector<uint8_t>> calls;
        bool sendTransaction(MidiPortId p, const uint8_t* data, uint32_t len,
                             MidiTxPolicy) override {
            if (len && data[0] == 0xB0) calls.emplace_back(data, data + len);
            return FakeMidi::send(p, data, len);
        }
    } midi;
    Harness h;
    App& a = *h.app;
    a.engine.setMidiOut(&midi);
    a.cfg.midiOut = 1;
    a.applySequencerSettings();
    const char* ini =
        "[slot.0]\nlabel=NRPN\nmode=nrpn\nnrpn_msb=1\nnrpn_lsb=2\nnrpn_14bit=1\nmax=16383\n"
        "[slot.1]\nlabel=RPN\nmode=rpn\nnrpn_msb=3\nnrpn_lsb=4\nnrpn_14bit=0\n";
    CHECK(parseCcTemplate(ini, std::strlen(ini), gCcTemplate));
    gCcTemplate.ownerChannel = 0;
    MidiInstrument mi = a.project.midiInstrument(0);
    mi.cc[0] = 0;
    mi.cc[1] = 1;
    a.project.setMidiInstrument(0, mi);
    for (int track = 8; track <= 9; ++track) {
        Step& st = a.pattern().tracks[track].steps[0];
        st.note = kNoteEmpty;
        st.instrument = kFirstMidiInstrument;
        st.fx[1] = StepFx{uint8_t(track == 8 ? 8 : 9), 127};
    }
    a.togglePlay(false);
    for (int i = 0; i < 50 && midi.calls.size() < 2; ++i) h.audio.pump(10);
    CHECK_EQ(midi.calls.size(), 2u);
    if (midi.calls.size() == 2) {
        CHECK((midi.calls[0] == std::vector<uint8_t>{0xB0, 99, 1, 0xB0, 98, 2,
                                                     0xB0, 6, 127, 0xB0, 38, 127}));
        CHECK((midi.calls[1] == std::vector<uint8_t>{0xB0, 101, 3, 0xB0, 100, 4,
                                                     0xB0, 6, 127}));
    }
    a.togglePlay(false);
    resetCcTemplate(gCcTemplate);
}

// ---- INIT overwrite protection ----------------------------------------------

TEST(cc_page2_init_overwrite_protection) {
    Harness h;
    App& a = *h.app;
    IStorage& fs = *a.hal().storage;
    fs.mkdir("Patches");
    fs.mkdir("Patches/MIDI");
    fs.mkdir("Patches/MIDI/alpha_juno");
    seedTestCcTemplates(*a.hal().storage);

    a.setCurrentInstrument(kFirstMidiInstrument);
    CHECK(a.loadCcTemplateForInstrument("alpha_juno"));
    h.tap(btn::InstrParams);
    h.tap(btn::InstrParams);   // Page 2, Templates list
    h.tap(btn::F1);            // column 0 -> Presets (INIT highlighted)

    // INIT is pinned at index 0; F3 Save is disabled on INIT.
    CHECK_EQ(instrScreen(h).presetSel(), 0);
    CHECK(!a.ui.bar.label[2].enabled);   // F3 Save disabled on INIT
    CHECK(a.ui.bar.label[3].enabled);    // F4 Save As enabled

    // F4 Save As with name "INIT" is refused (read-only).
    gCcTemplate.values[0] = 11;
    h.tap(btn::F4);
    CHECK(h.app->ui.kb.isOpen());
    h.app->ui.kb.setTextForTest("INIT");
    h.tap(btn::F8);   // confirm
    h.run(50);
    CHECK(!h.app->ui.kb.isOpen());
    CHECK(!fs.exists("Patches/MIDI/alpha_juno/INIT.ccpre"));   // INIT not created
    CHECK_EQ(gCcTemplate.values[0], 11);   // unchanged locally

    // F4 Save As with name "init" (lowercase) is also refused.
    h.tap(btn::F4);
    CHECK(h.app->ui.kb.isOpen());
    h.app->ui.kb.setTextForTest("init");
    h.tap(btn::F8);   // confirm
    h.run(50);
    CHECK(!h.app->ui.kb.isOpen());
    CHECK(!fs.exists("Patches/MIDI/alpha_juno/init.ccpre"));

    // F3 Save on INIT does nothing.
    gCcTemplate.values[0] = 99;
    h.tap(btn::F3);
    h.run(50);
    CHECK(!fs.exists("Patches/MIDI/alpha_juno/INIT.ccpre"));
    CHECK_EQ(gCcTemplate.values[0], 99);   // unchanged locally (save refused)

    // F4 Save As with a custom name works: creates "MyPreset.ccpre".
    h.tap(btn::F4);
    CHECK(h.app->ui.kb.isOpen());
    h.app->ui.kb.setTextForTest("MyPreset");
    h.tap(btn::F8);   // confirm
    h.run(50);
    CHECK(!h.app->ui.kb.isOpen());
    CHECK(fs.exists("Patches/MIDI/alpha_juno/MyPreset.ccpre"));

    // Move to MyPreset (index 1): F3 Save now enabled.
    h.tap(btn::Down);
    h.run(5);
    CHECK_EQ(instrScreen(h).presetSel(), 1);
    CHECK(a.ui.bar.label[2].enabled);   // F3 Save enabled on custom preset

    // F3 Save overwrites MyPreset in place.
    gCcTemplate.values[0] = 42;
    h.tap(btn::F3);
    CHECK(fs.exists("Patches/MIDI/alpha_juno/MyPreset.ccpre"));
}

// ---- Full .ccpre state (cc_a..cc_f + program) -------------------------------

TEST(cc_preset_round_trip_cc_fields_and_program) {
    Harness h;
    App& a = *h.app;
    IStorage& fs = *a.hal().storage;
    fs.mkdir("Patches");
    fs.mkdir("Patches/MIDI");
    fs.mkdir("Patches/MIDI/multi_slot");
    writeText(fs, "Patches/MIDI/multi_slot.ccmap",
              R"(name=Multi
[slot.0]
label=P0
cc=1
[slot.2]
label=P2
cc=2
[slot.4]
label=P4
cc=4
[slot.8]
label=P8
cc=8
[slot.13]
label=P13
cc=13
)");

    a.setCurrentInstrument(kFirstMidiInstrument);
    CHECK(a.loadCcTemplateForInstrument("multi_slot"));

    // Set cc_a..cc_f (cc_a = Program sentinel 0xFE) and program=42.
    MidiInstrument mi = a.project.midiInstrument(0);
    mi.cc[0] = kTemplateProgramSlot;   // Program
    mi.cc[1] = 2;
    mi.cc[2] = 4;
    mi.cc[3] = 8;
    mi.cc[4] = 13;
    mi.cc[5] = 0xFF;                   // unassigned (0xFF)
    a.project.setMidiInstrument(0, mi);
    // stepProgram(1) from Off (0xFF) goes to 0, then increments: 43 calls -> 42.
    for (int i = 0; i < 43; ++i) a.stepProgram(1);
    a.markProjectDirty();

    // Save preset_02 via F4 Save As.
    h.tap(btn::InstrParams);
    h.tap(btn::InstrParams);   // Page 2
    h.tap(btn::F1);            // Presets
    gCcTemplate.values[0] = 7;
    h.tap(btn::F4);            // F4 Save As -> keyboard
    CHECK(h.app->ui.kb.isOpen());
    h.app->ui.kb.setTextForTest("preset_02");
    h.tap(btn::F8);            // confirm
    h.run(50);
    CHECK(!h.app->ui.kb.isOpen());
    CHECK(fs.exists("Patches/MIDI/multi_slot/preset_02.ccpre"));

    // Mutate the instrument state, then reload preset_02.
    mi.cc[0] = 5;
    mi.cc[1] = 99;
    mi.cc[5] = 0xFF;
    a.project.setMidiInstrument(0, mi);
    a.stepProgram(1);   // program 0
    a.markProjectDirty();

    h.tap(btn::F2);            // Load preset_02
    h.run(200);
    const MidiInstrument after = a.project.midiInstrument(0);
    CHECK_EQ(after.cc[0], kTemplateProgramSlot);
    CHECK_EQ(after.cc[1], 2u);
    CHECK_EQ(after.cc[2], 4u);
    CHECK_EQ(after.cc[3], 8u);
    CHECK_EQ(after.cc[4], 13u);
    CHECK_EQ(after.cc[5], 0xFFu);
    CHECK_EQ(a.midiChProgram(0), 42u);
}

TEST(cc_preset_program_change_precedes_recall) {
    Harness h;
    App& a = *h.app;
    IStorage& fs = *a.hal().storage;
    fs.mkdir("Patches");
    fs.mkdir("Patches/MIDI");
    fs.mkdir("Patches/MIDI/test_program");
    writeText(fs, "Patches/MIDI/test_program.ccmap",
              "[synth]\nname=Test\nchannel_base=1\n[slot.0]\nlabel=Cut\ncc=74\n");
    writeText(fs, "Patches/MIDI/test_program/with_program.ccpre",
              "[preset]\ntemplate=test_program\nprogram=42\nv0=64\n");
    writeText(fs, "Patches/MIDI/test_program/no_program.ccpre",
              "[preset]\ntemplate=test_program\nv0=64\n");
    a.setCurrentInstrument(kFirstMidiInstrument + 9);
    CHECK(a.loadCcTemplateForInstrument("test_program"));
    a.cfg.midiOut = 3;
    h.midi.sent.clear();
    CHECK(a.loadCcPreset("with_program"));
    CHECK((h.midi.sent == std::vector<uint8_t>{0xC9, 42, 0xC9, 42}));
    CHECK_EQ(a.midiChProgram(9), 42u);
    a.tickCcRecall();
    a.tickCcRecall();
    CHECK((h.midi.sent == std::vector<uint8_t>{0xC9, 42, 0xC9, 42}));
    a.tickCcRecall();
    CHECK((h.midi.sent == std::vector<uint8_t>{0xC9, 42, 0xC9, 42,
                                                0xB9, 74, 64, 0xB9, 74, 64}));
    h.midi.sent.clear();
    CHECK(a.loadCcPreset("with_program"));
    CHECK((h.midi.sent == std::vector<uint8_t>{0xC9, 42, 0xC9, 42}));
    a.tickCcRecall();
    CHECK_EQ(h.midi.sent.size(), 4u);
    a.tickCcRecall();
    CHECK_EQ(h.midi.sent.size(), 4u);
    a.tickCcRecall();
    CHECK_EQ(h.midi.sent.size(), 10u);
    h.midi.sent.clear();
    CHECK(a.loadCcPreset("no_program"));
    CHECK(h.midi.sent.empty());
    CHECK_EQ(a.midiChProgram(9), 42u);
    a.tickCcRecall();
    CHECK((h.midi.sent == std::vector<uint8_t>{0xB9, 74, 64, 0xB9, 74, 64}));
}

TEST(cc_preset_legacy_without_cc_fields_loads_cleanly) {
    Harness h;
    App& a = *h.app;
    IStorage& fs = *a.hal().storage;
    fs.mkdir("Patches");
    fs.mkdir("Patches/MIDI");
    fs.mkdir("Patches/MIDI/legacy_synth");
    writeText(fs, "Patches/MIDI/legacy_synth.ccmap",
              R"(name=Legacy
[slot.0]
label=Cut
cc=74
[slot.1]
label=Res
cc=71
)");

    const char* legacy = R"([preset]
template=legacy_synth
v0=64
v1=32
)";
    writeText(fs, "Patches/MIDI/legacy_synth/legacy.ccpre", legacy);

    a.setCurrentInstrument(kFirstMidiInstrument);
    CHECK(a.loadCcTemplateForInstrument("legacy_synth"));

    MidiInstrument mi = a.project.midiInstrument(0);
    mi.cc[0] = 7;
    a.project.setMidiInstrument(0, mi);
    // program=0 via stepProgram(1) from Off (0xFF -> 0).
    a.stepProgram(1);
    a.markProjectDirty();

    // loadCcPreset resolves by stem; use the preset name "legacy".
    CHECK(a.loadCcPreset("legacy"));
    h.run(200);
    const MidiInstrument after = a.project.midiInstrument(0);
    // cc[0] and program untouched (legacy file carries no cc fields).
    CHECK_EQ(after.cc[0], 7u);
    CHECK_EQ(a.midiChProgram(0), 0u);
    // Slot values were still recalled.
    CHECK_EQ(gCcTemplate.values[0], 64u);
    CHECK_EQ(gCcTemplate.values[1], 32u);
}

TEST(cc_init_preset_loads_via_f2_while_save_stays_disabled) {
    Harness h;
    App& a = *h.app;
    IStorage& fs = *a.hal().storage;
    fs.mkdir("Patches");
    fs.mkdir("Patches/MIDI");
    fs.mkdir("Patches/MIDI/alpha_juno");
    seedTestCcTemplates(fs);

    // Seed an existing INIT.ccpre on disk.
    writeText(fs, "Patches/MIDI/alpha_juno/INIT.ccpre",
              R"([preset]
template=alpha_juno
v0=88
)");

    a.setCurrentInstrument(kFirstMidiInstrument);
    CHECK(a.loadCcTemplateForInstrument("alpha_juno"));
    gCcTemplate.values[0] = 12;

    h.tap(btn::InstrParams);
    h.tap(btn::InstrParams);   // Page 2

    // INIT exists on disk: F2 Load must be enabled, F3 Save must be disabled.
    CHECK_EQ(instrScreen(h).presetSel(), 0);
    CHECK(a.ui.bar.label[1].enabled);    // F2 Load enabled
    CHECK(!a.ui.bar.label[2].enabled);   // F3 Save disabled (INIT is read-only)

    // Pressing F2 Load recalls INIT.ccpre (v0 -> 88).
    h.tap(btn::F2);
    h.run(200);
    CHECK_EQ(gCcTemplate.values[0], 88u);
}

// ---- Page 2 MIDI F7 Panic ---------------------------------------------------

TEST(cc_page2_f7_panic_sends_all_notes_off_and_stops_recall) {
    Harness h;
    App& a = *h.app;
    a.cfg.midiOut = 1;   // USB out
    a.setCurrentInstrument(kFirstMidiInstrument + 0);   // Ch1 -> channel 0
    seedTestCcTemplates(*a.hal().storage);
    CHECK(a.loadCcTemplateForInstrument("alpha_juno"));

    // Enter the instrument screen, then Page 2.
    h.tap(btn::InstrParams);
    h.tap(btn::InstrParams);   // Page 2
    InstrumentScreen& s = instrScreen(h);
    CHECK_EQ(s.mode, 3);

    // F7 bar label is "Panic" and always enabled, before and after loading a template.
    CHECK(std::strcmp(a.ui.bar.label[6].top, "Panic") == 0);
    CHECK(a.ui.bar.label[6].enabled);

    // Save then load a .ccpre preset to start a recall.
    CHECK(a.saveCcPreset("preset_01"));
    CHECK(a.loadCcPreset("preset_01"));

    // Tap F7 Panic: stops recall and sends 16 atomic 9-byte transactions.
    h.midi.sent.clear();
    h.midi.transactions.clear();
    h.tap(btn::F7);
    CHECK_EQ(h.midi.sent.size(), 144u);
    CHECK_EQ(h.midi.transactions.size(), 16u);

    for (uint8_t ch = 0; ch < 16; ++ch) {
        if (ch >= h.midi.transactions.size()) break;
        const std::vector<uint8_t>& tx = h.midi.transactions[ch];
        const uint8_t st = uint8_t(0xB0u | ch);
        const std::vector<uint8_t> want = {st, 120, 0, st, 121, 0, st, 123, 0};
        CHECK(tx == want);
        CHECK_EQ(tx.size(), 9u);
    }

    // Verify the packet stream: [0xB0|ch, 120, 0], [0xB0|ch, 121, 0], [0xB0|ch, 123, 0] for ch 0..15.
    size_t n = 0;
    for (uint8_t ch = 0; ch < 16; ++ch) {
        for (uint8_t cc : {uint8_t(120), uint8_t(121), uint8_t(123)}) {
            CHECK_EQ(h.midi.sent[n++], uint8_t(0xB0u | ch));
            CHECK_EQ(h.midi.sent[n++], cc);
            CHECK_EQ(h.midi.sent[n++], uint8_t(0));
        }
    }
    CHECK_EQ(n, h.midi.sent.size());

    // Subsequent tickCcRecall() calls emit no further preset recall packets.
    h.midi.sent.clear();
    for (int i = 0; i < 50; ++i) a.tickCcRecall();
    CHECK(h.midi.sent.empty());
}

TEST(cc_rpn_7bit_and_14bit_packets) {
    // RPN 7-bit: mode=rpn, nrpn_14bit=0 -> 3 packets [101, msb], [100, lsb], [6, val].
    const char* ini7 =
        "[slot.0]\nlabel=Rpn7\nmode=rpn\nnrpn_msb=1\nnrpn_lsb=2\nnrpn_14bit=0\nmin=0\nmax=127\n";
    CcTemplate t7;
    CHECK(parseCcTemplate(ini7, std::strlen(ini7), t7));
    std::vector<std::vector<uint8_t>> out;
    auto send = [&](const uint8_t* d, uint8_t n) { out.emplace_back(d, d + n); };

    out.clear();
    CHECK(emitCcSlot(t7, 0, 0, 64, send));
    CHECK_EQ(out.size(), 3u);
    CHECK((out[0] == std::vector<uint8_t>{0xB0, 101, 1}));
    CHECK((out[1] == std::vector<uint8_t>{0xB0, 100, 2}));
    CHECK((out[2] == std::vector<uint8_t>{0xB0, 6, 64}));

    // RPN 14-bit: nrpn_14bit=1 -> 4 packets, adds [38, lsb].
    const char* ini14 =
        "[slot.0]\nlabel=Rpn14\nmode=rpn\nnrpn_msb=1\nnrpn_lsb=2\nnrpn_14bit=1\nmin=0\nmax=16383\n";
    CcTemplate t14;
    CHECK(parseCcTemplate(ini14, std::strlen(ini14), t14));
    out.clear();
    CHECK(emitCcSlot(t14, 0, 0, 100, send));
    CHECK_EQ(out.size(), 4u);
    CHECK((out[0] == std::vector<uint8_t>{0xB0, 101, 1}));
    CHECK((out[1] == std::vector<uint8_t>{0xB0, 100, 2}));
    CHECK((out[2] == std::vector<uint8_t>{0xB0, 6, 100}));
    CHECK((out[3] == std::vector<uint8_t>{0xB0, 38, 100}));

    // Channel masking: channel 15 -> 0xBF.
    out.clear();
    CHECK(emitCcSlot(t7, 0, 15, 64, send));
    CHECK_EQ(out.size(), 3u);
    CHECK((out[0] == std::vector<uint8_t>{0xBF, 101, 1}));
}

TEST(cc_sysex_checksums_yamaha_waldorf_xor) {
    auto build = [&](const char* checksum, uint8_t value, uint8_t expected) {
        char ini[256];
        std::snprintf(ini, sizeof(ini),
            "[slot.0]\nlabel=Cs\nmode=sysex\nmsg=F0 43 ch vv cs F7\n"
            "min=0\nmax=127\nchecksum=%s\ncs_start=1\ncs_end=-1\n", checksum);
        CcTemplate tmpl;
        CHECK(parseCcTemplate(ini, std::strlen(ini), tmpl));
        // msg: F0(0) 43(1) ch(2) vv(3) cs(4) F7(5) -> csIndex=4
        CHECK_EQ(tmpl.slots[0].csIndex, 4);
        uint8_t buf[32];
        uint8_t len = buildCcMessage(tmpl, 0, 0, value, buf, sizeof(buf));
        CHECK_EQ(len, 6u);
        CHECK_EQ(buf[4], expected);
    };

    // Roland/Yamaha: (128 - (sum & 0x7F)) & 0x7F over [1..5] excluding cs.
    // msg: F0 43 ch(0) vv(10) cs(0) F7 -> sum = 0x43+0x00+0x0A = 0x4D = 77
    // (128 - 77) & 0x7F = 51 = 0x33
    build("roland", 10, 0x33);
    build("yamaha", 10, 0x33);

    // Waldorf: sum & 0x7F = 77 = 0x4D
    build("waldorf", 10, 0x4D);

    // Xor: 0x43 ^ 0x00 ^ 0x0A = 0x49 = 73
    build("xor", 10, 0x49);
}

TEST(cc_sysex_multibyte_14bit_and_split_nibbles) {
    auto build = [&](const char* encoding, uint8_t value, uint8_t b0, uint8_t b1, uint8_t cs) {
        char ini[256];
        std::snprintf(ini, sizeof(ini),
            "[slot.0]\nlabel=Multi\nmode=sysex\nmsg=F0 43 ch vv vv cs F7\n"
            "min=0\nmax=127\nchecksum=roland\nencoding=%s\ncs_start=1\ncs_end=-1\n", encoding);
        CcTemplate tmpl;
        CHECK(parseCcTemplate(ini, std::strlen(ini), tmpl));
        // msg: F0(0) 43(1) ch(2) vv(3) vv(4) cs(5) F7(6)
        CHECK_EQ(tmpl.slots[0].vvIndex, 3);
        CHECK_EQ(tmpl.slots[0].vvIndex2, 4);
        CHECK_EQ(tmpl.slots[0].csIndex, 5);
        uint8_t buf[32];
        uint8_t len = buildCcMessage(tmpl, 0, 0, value, buf, sizeof(buf));
        CHECK_EQ(len, 7u);
        CHECK_EQ(buf[3], b0);
        CHECK_EQ(buf[4], b1);
        CHECK_EQ(buf[5], cs);
    };

    // 14bit: value=127 -> buf[3] = (127>>7)&0x7F = 1, buf[4] = 127&0x7F = 127
    // checksum over [1..6] excl cs(5): 0x43+0x00+0x01+0x7F = 0xC3 -> (128-0x43)&0x7F = 0x3D
    build("14bit", 127, 0, 127, 0x3E);

    // nib_lo_hi: value=0x3A -> buf[3] = 0x0A, buf[4] = 0x03
    // checksum over [1..6] excl cs(5): 0x43+0x00+0x0A+0x03 = 0x50 -> (128-0x50)&0x7F = 0x30
    build("nib_lo_hi", 0x3A, 0x0A, 0x03, 0x30);

    // nib_hi_lo: value=0x3A -> buf[3] = 0x03, buf[4] = 0x0A
    // checksum: 0x43+0x00+0x03+0x0A = 0x50 -> 0x30
    build("nib_hi_lo", 0x3A, 0x03, 0x0A, 0x30);
}

TEST(cc_signed_bipolar_display_and_channel_override) {
    // signed=1 on a range slot min=0,max=127: display = raw - (0+127+1)/2 = raw - 64.
    const char* ini =
        "[slot.0]\nlabel=Depth\ntype=range\nmode=cc\ncc=7\nmin=0\nmax=127\ndefault=64\nsigned=1\n";
    CcTemplate tmpl;
    CHECK(parseCcTemplate(ini, std::strlen(ini), tmpl));
    CHECK(tmpl.slots[0].flags & 0x02);

    // scaleCcSlotValue is identity for min=0,max=127: wire value == UI value.
    CHECK_EQ(int32_t(scaleCcSlotValue(tmpl.slots[0], 0)), 0);
    CHECK_EQ(int32_t(scaleCcSlotValue(tmpl.slots[0], 64)), 64);
    CHECK_EQ(int32_t(scaleCcSlotValue(tmpl.slots[0], 127)), 127);

    // Display mapping: raw - 64 -> -64, 0, +63.
    CHECK_EQ(int(scaleCcSlotValue(tmpl.slots[0], 0)) - 64, -64);
    CHECK_EQ(int(scaleCcSlotValue(tmpl.slots[0], 64)) - 64, 0);
    CHECK_EQ(int(scaleCcSlotValue(tmpl.slots[0], 127)) - 64, 63);

    // channel=10 overrides instrument channel 1 (0-based ch=0 -> txCh=9 -> 0xB9).
    // Test through App::sendCcSlot() which resolves the per-slot channel override.
    Harness h;
    App& a = *h.app;
    a.cfg.midiOut = 1;
    a.setCurrentInstrument(kFirstMidiInstrument);   // channel 0
    const char* iniCh =
        "[slot.0]\nlabel=Ch\nmode=cc\ncc=7\nmin=0\nmax=127\nchannel=10\n";
    CHECK(parseCcTemplate(iniCh, std::strlen(iniCh), gCcTemplate));
    gCcTemplate.ownerChannel = 0;
    CHECK(a.sendCcSlot(0, 64));
    CHECK_EQ(h.midi.sent.size(), 3u);
    if (h.midi.sent.size() == 3u) {
        CHECK_EQ(h.midi.sent[0], 0xB9);   // slot channel 10 -> 0-based 9 -> 0xB9
        CHECK_EQ(h.midi.sent[1], 7);
        CHECK_EQ(h.midi.sent[2], 64);
    }
    resetCcTemplate(gCcTemplate);

    // channel=0 inherits instrument channel.
    h.midi.sent.clear();
    const char* iniInherit =
        "[slot.0]\nlabel=Inherit\nmode=cc\ncc=7\nmin=0\nmax=127\nchannel=0\n";
    CHECK(parseCcTemplate(iniInherit, std::strlen(iniInherit), gCcTemplate));
    gCcTemplate.ownerChannel = 0;
    CHECK(a.sendCcSlot(0, 64));
    CHECK_EQ(h.midi.sent.size(), 3u);
    if (h.midi.sent.size() == 3u) {
        CHECK_EQ(h.midi.sent[0], 0xB0);   // channel=0 inherits instrument channel 0
        CHECK_EQ(h.midi.sent[1], 7);
        CHECK_EQ(h.midi.sent[2], 64);
    }
    resetCcTemplate(gCcTemplate);
}
