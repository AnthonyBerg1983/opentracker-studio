// Pattern edit operations (spec 06 §1.6-§1.11) and the undo ring (spec 05 §5.1).
#include <array>
#include <cstring>
#include <vector>

#include "test.h"

#include "app/pattern_ops.h"
#include "app/undo.h"
#include "sequencer/seq_tables.h"
#include "mem_storage.h"

using namespace ot;

static SelRect rect(int s0, int s1, int t0, int t1) {
    SelRect r;
    r.s0 = s0;
    r.s1 = s1;
    r.t0 = t0;
    r.t1 = t1;
    return r;
}

TEST(insert_and_backspace) {
    Pattern p;
    p.setDefault();
    for (int s = 0; s < 4; ++s) p.tracks[0].steps[s].note = int8_t(40 + s);
    pops::insertRows(p, rect(1, 1, 0, 0));
    CHECK(p.tracks[0].steps[0].note == 40);
    CHECK(p.tracks[0].steps[1].note == kNoteEmpty);
    CHECK(p.tracks[0].steps[2].note == 41);
    CHECK(p.tracks[0].steps[4].note == 43);
    CHECK(pops::backspaceRows(p, rect(2, 2, 0, 0)));
    CHECK(p.tracks[0].steps[1].note == 41);
    CHECK(!pops::backspaceRows(p, rect(0, 0, 0, 0)));
}

TEST(clear_modes) {
    Pattern p;
    p.setDefault();
    Step& s = p.tracks[2].steps[3];
    s.note = 60;
    s.instrument = 5;
    s.fx[0] = {18, 50};
    s.fx[1] = {31, 20};
    pops::clearRect(p, rect(3, 3, 2, 2), ColMode::Fx1);
    CHECK(s.fx[0].type == 0 && s.fx[0].value == 50 && s.fx[1].type == 31);
    pops::clearRect(p, rect(3, 3, 2, 2), ColMode::Note);
    CHECK(s.note == kNoteEmpty && s.instrument == 0 && s.fx[1].type == 0);
}

TEST(write_note_rules) {
    Pattern p;
    p.setDefault();
    pops::writeNote(p, rect(0, 0, 0, 0), 64, 7);
    CHECK(p.tracks[0].steps[0].note == 64 && p.tracks[0].steps[0].instrument == 7);
    pops::writeNote(p, rect(0, 0, 9, 9), 64, 7);   // MIDI track maps instrument to 48..63
    CHECK(p.tracks[9].steps[0].instrument == 48);
    // Rectangle: only cells holding a note change.
    pops::writeNote(p, rect(0, 3, 0, 0), 50, 7);
    CHECK(p.tracks[0].steps[0].note == 50 && p.tracks[0].steps[1].note == kNoteEmpty);
    // Encoder on an empty cell: down gives fade/cut/off.
    CHECK(pops::stepNote(p, rect(5, 5, 0, 0), -1, 0) == kNoteFade);
    CHECK(pops::stepNote(p, rect(6, 6, 0, 0), 1, 0) == 60);
}

TEST(duplicate_expand_shrink_limits) {
    Pattern p;
    p.setDefault();
    pops::setLength(p, 128);
    CHECK(!pops::duplicate(p));
    CHECK(!pops::expand(p));
    pops::setLength(p, 1);
    CHECK(!pops::shrink(p));
    pops::setLength(p, 3);
    p.tracks[0].steps[2].note = 10;
    CHECK(pops::shrink(p));
    CHECK(pops::length(p) == 2);
    CHECK(p.tracks[0].steps[1].note == 10);
}

TEST(invert_and_paste) {
    Pattern p, clip;
    p.setDefault();
    for (int s = 0; s < 4; ++s) p.tracks[0].steps[s].note = int8_t(s);
    pops::invert(p, rect(0, 3, 0, 0), ColMode::All);
    CHECK(p.tracks[0].steps[0].note == 3 && p.tracks[0].steps[3].note == 0);
    clip = p;
    pops::paste(p, clip, rect(0, 1, 0, 0), 30, 11, ColMode::All, 0);
    CHECK(p.tracks[11].steps[30].note == kNoteEmpty);   // sample instrument dropped on MIDI track
    pops::paste(p, clip, rect(0, 3, 0, 0), 30, 1, ColMode::All, 0);
    CHECK(p.tracks[1].steps[30].note == 3 && p.tracks[1].steps[31].note == 2);
    CHECK(p.tracks[1].steps[32].note == kNoteEmpty);   // beyond length 32 dropped
}

static uint32_t lcg(void* c) {
    auto* s = static_cast<uint32_t*>(c);
    *s = *s * 1664525u + 1013904223u;
    return *s >> 8;
}

TEST(fill_every_n_and_from_to) {
    Pattern p;
    p.setDefault();
    pops::FillParams f;
    f.where = 5;
    f.param[5] = 4;
    f.type = 1;
    f.from = 48;
    f.to = 60;
    f.scaleOrFx = 0;
    uint32_t seed = 1;
    pops::fill(p, rect(0, 15, 0, 0), 0, f, 0, 3, lcg, &seed);
    CHECK(p.tracks[0].steps[0].note == 48);
    CHECK(p.tracks[0].steps[1].note == kNoteEmpty);
    CHECK(p.tracks[0].steps[4].note == 48 + 12 * 4 / 15);
    CHECK(p.tracks[0].steps[0].instrument == 3);
    // Euclidean: 4 events over 16 rows.
    Pattern q;
    q.setDefault();
    f.where = 6;
    f.param[6] = 4;
    f.type = 0;
    pops::fill(q, rect(0, 15, 1, 1), 0, f, 0, 0, lcg, &seed);
    int n = 0;
    for (int s = 0; s < 16; ++s) n += q.tracks[1].steps[s].note >= 0;
    CHECK(n == 4);
}

TEST(undo_ring_depth) {
    std::vector<Pattern> slots(20);
    uint8_t nums[20];
    UndoRing u;
    u.attach(slots.data(), nums, 20);
    Pattern cur;
    cur.setDefault();
    for (int i = 0; i < 25; ++i) {
        u.push(cur, 1);
        cur.tracks[0].steps[0].note = int8_t(i);
    }
    CHECK(u.depth() == 19);
    int undone = 0;
    uint8_t num;
    while (u.undo(cur, 1, &num)) ++undone;
    CHECK(undone == 19);
    CHECK(cur.tracks[0].steps[0].note == 5);
    int redone = 0;
    while (u.redo(cur, 1, &num)) ++redone;
    CHECK(redone == 19);
    CHECK(cur.tracks[0].steps[0].note == 24);
}

// 2.x (2x-01 §2.5): paste reaches tracks 13..16 and clamps at track 16;
// a sample cell pasted onto a MIDI track (9..16) drops its note.
TEST(paste_over_16_tracks_clamps) {
    std::vector<Pattern> buf(2);
    Pattern& p = buf[0];
    Pattern& clip = buf[1];
    p.setDefault();
    clip.setDefault();
    for (int t = 0; t < 4; ++t) {
        clip.tracks[t].steps[0].note = int8_t(50 + t);
        clip.tracks[t].steps[0].instrument = uint8_t(t < 2 ? kFirstMidiInstrument + t : 3);
    }
    pops::paste(p, clip, rect(0, 0, 0, 3), 0, 13, ColMode::All, 0);
    CHECK_EQ(int(p.tracks[13].steps[0].note), 50);
    CHECK_EQ(int(p.tracks[14].steps[0].note), 51);
    CHECK(p.tracks[15].steps[0].note == kNoteEmpty);   // sample instrument dropped on a MIDI track
    CHECK(p.tracks[12].steps[0].note == kNoteEmpty);
    // Clear / invert / insert accept rectangles up to 16 tracks wide.
    pops::clearRect(p, rect(0, 0, 0, kTrackCount - 1), ColMode::All);
    CHECK(p.tracks[14].steps[0].note == kNoteEmpty);
    p.tracks[15].steps[0].note = 70;
    pops::insertRows(p, rect(0, 0, 0, kTrackCount - 1));
    CHECK_EQ(int(p.tracks[15].steps[1].note), 70);
    pops::setLength(p, 16);
    CHECK_EQ(int(p.tracks[15].lastStep), 15);
}

TEST(write_instrument_selection_moves_off_steps_too) {
    // 2.x (user request): changing the instrument of a selection also moves
    // its OFF / CUT / FADE steps; empty steps stay empty.
    Pattern p;
    Track& t = p.tracks[0];
    t.steps[0].note = 60;
    t.steps[0].instrument = 1;
    t.steps[1].note = kNoteOff;
    t.steps[1].instrument = 1;
    t.steps[2].note = kNoteCut;
    t.steps[2].instrument = 1;
    pops::writeInstrument(p, rect(0, 3, 0, 0), 5);
    CHECK_EQ(int(t.steps[0].instrument), 5);
    CHECK_EQ(int(t.steps[1].instrument), 5);
    CHECK_EQ(int(t.steps[2].instrument), 5);
    CHECK(t.steps[3].note == kNoteEmpty);
}

TEST(new_fx_type_value_inside_its_range) {
    // MANUAL_AUDIT_2026-10-23 #9 (manual p.176 Bit Depth "4-16 Bits"):
    // choosing an Fx type writes a value inside that Fx's range (Bit Depth
    // stored 0, shown "E  0").
    Pattern p;
    const SelRect r = rect(0, 0, 0, 0);
    for (int i = 1; i < kFxCount; ++i) {
        const uint8_t t = kFxMenuOrder[i];
        pops::writeFxType(p, r, 2, t);
        const uint8_t v = p.tracks[0].steps[0].fx[fxSlotForColumn(2)].value;
        CHECK(v >= seq::fxMin(t) && v <= seq::fxMax(t));
    }
    pops::writeFxType(p, r, 2, uint8_t(FxId::BitDepth));
    CHECK_EQ(int(p.tracks[0].steps[0].fx[fxSlotForColumn(2)].value), 4);
}

// --- Z, the synth preset command -----------------------------------------------

namespace {
const StepFx& fxAt(const Pattern& p, int col, int s = 0, int t = 0) { return p.tracks[t].steps[s].fx[fxSlotForColumn(col)]; }
bool isZ(const StepFx& f, int n) { return f.type == 0 && f.value == kFxPresetCmdBase + n; }
}  // namespace

TEST(write_preset_fx_stores_type0_value_d0) {
    Pattern p;
    const SelRect r = rect(0, 0, 0, 0);
    pops::writeFxType(p, r, 2, kFxSynthPreset);
    CHECK(isZ(fxAt(p, 2), 0));
    pops::writeFxValue(p, r, 2, 5);
    CHECK(isZ(fxAt(p, 2), 5));
    pops::writeFxValue(p, r, 2, 200);   // clamped to its range
    CHECK(isZ(fxAt(p, 2), kSynthPresetCount));
    pops::writeFxType(p, r, 2, kFxSynthPreset);   // the same type keeps its value
    CHECK(isZ(fxAt(p, 2), kSynthPresetCount));
    pops::writeFxType(p, r, 2, uint8_t(FxId::Volume));
    CHECK_EQ(int(fxAt(p, 2).type), int(uint8_t(FxId::Volume)));
    CHECK(fxAt(p, 2).value <= 100);
    pops::writeFxType(p, r, 2, kFxSynthPreset);
    pops::writeFxType(p, r, 2, 0);
    CHECK(!isPresetCmd(fxAt(p, 2).type, fxAt(p, 2).value));
}

TEST(preset_value_step_and_pad_stay_0_to_8) {
    Pattern p;
    const SelRect r = rect(0, 0, 0, 0);
    pops::writeFxType(p, r, 3, kFxSynthPreset);
    pops::stepFxValue(p, r, 3, 3);
    CHECK(isZ(fxAt(p, 3), 3));
    pops::stepFxValue(p, r, 3, 50);
    CHECK(isZ(fxAt(p, 3), 8));
    pops::stepFxValue(p, r, 3, -50);
    CHECK(isZ(fxAt(p, 3), 0));
    CHECK_EQ(int(pops::fxValueFromPad(kFxSynthPreset, 2)), 2);
    CHECK_EQ(int(pops::fxValueFromPad(kFxSynthPreset, 40)), 8);
    // A selection steps its Z cells too.
    pops::writeFxType(p, rect(0, 2, 0, 0), 3, kFxSynthPreset);
    pops::stepFxValue(p, rect(0, 2, 0, 0), 3, 1);
    CHECK(isZ(fxAt(p, 3, 2), 1));
}

TEST(step_fx_type_traverses_track_fx_before_preset_and_wraps_to_none) {
    Pattern p;
    const SelRect r = rect(0, 0, 0, 0);
    pops::writeFxType(p, r, 2, uint8_t(FxId::BreakPattern));
    pops::stepFxType(p, r, 2, 1);
    CHECK_EQ(int(fxAt(p, 2).type), int(uint8_t(FxId::TrackJump)));
    pops::stepFxType(p, r, 2, 1);
    CHECK_EQ(int(fxAt(p, 2).type), int(uint8_t(FxId::TrackDirection)));
    pops::stepFxType(p, r, 2, 1);
    CHECK_EQ(int(fxAt(p, 2).type), int(uint8_t(FxId::TrackClock)));
    pops::stepFxType(p, r, 2, 1);
    CHECK_EQ(int(fxAt(p, 2).type), int(uint8_t(FxId::TrackStop)));
    pops::stepFxType(p, r, 2, 1);
    CHECK_EQ(int(fxAt(p, 2).type), int(uint8_t(FxId::SkipStep)));
    pops::stepFxType(p, r, 2, 1);
    CHECK(isZ(fxAt(p, 2), 0));
    CHECK_EQ(pops::fxOrderIndex(kFxSynthPreset), kFxListCount - 1);
    pops::stepFxType(p, r, 2, 1);
    CHECK_EQ(int(fxAt(p, 2).type), 0);
    CHECK(!isPresetCmd(fxAt(p, 2).type, fxAt(p, 2).value));
    pops::writeFxType(p, r, 2, kFxSynthPreset);
    pops::stepFxType(p, r, 2, -1);
    CHECK_EQ(int(fxAt(p, 2).type), int(uint8_t(FxId::SkipStep)));
}

TEST(clear_cols_zeroes_preset_cmd_in_every_mode) {
    for (ColMode m : {ColMode::All, ColMode::Fx1, ColMode::Fx2}) {
        Pattern p;
        for (int c = 2; c <= 3; ++c) {
            pops::writeFxType(p, rect(0, 0, 0, 0), c, kFxSynthPreset);
            pops::writeFxValue(p, rect(0, 0, 0, 0), c, 4);
        }
        pops::clearRect(p, rect(0, 0, 0, 0), m);
        if (m != ColMode::Fx2) CHECK(!isPresetCmd(p.tracks[0].steps[0].fx[0].type, p.tracks[0].steps[0].fx[0].value));
        if (m != ColMode::Fx1) CHECK(!isPresetCmd(p.tracks[0].steps[0].fx[1].type, p.tracks[0].steps[0].fx[1].value));
    }
    // Note mode on a sample step drops the FX types: no Z may appear or stay.
    Pattern p;
    p.tracks[0].steps[0].note = 60;
    p.tracks[0].steps[0].fx[0] = StepFx{uint8_t(FxId::SlideUp), 210};
    p.tracks[0].steps[0].fx[1] = StepFx{0, uint8_t(kFxPresetCmdBase + 2)};
    pops::clearRect(p, rect(0, 0, 0, 0), ColMode::Note);
    CHECK(!isPresetCmd(p.tracks[0].steps[0].fx[0].type, p.tracks[0].steps[0].fx[0].value));
    CHECK(!isPresetCmd(p.tracks[0].steps[0].fx[1].type, p.tracks[0].steps[0].fx[1].value));
}

TEST(fill_random_never_writes_preset) {
    Pattern p;
    pops::FillParams f;
    f.scaleOrFx = -1;   // a random type
    f.type = 2;
    f.from = 0;
    f.to = 255;
    uint32_t seed = 12345;
    pops::fill(p, rect(0, 127, 0, 0), 2, f, 60, 0,
               [](void* c) { uint32_t& x = *static_cast<uint32_t*>(c); x = x * 1664525u + 1013904223u; return x >> 8; }, &seed);
    for (int s = 0; s < 128; ++s) CHECK(!isPresetCmd(fxAt(p, 2, s).type, fxAt(p, 2, s).value));
}

TEST(fill_counts_a_z_step_as_having_fx) {
    for (int where : {2, 3}) {   // Fx, No Fx
        Pattern p;
        pops::writeFxType(p, rect(1, 1, 0, 0), 2, kFxSynthPreset);
        pops::writeFxValue(p, rect(1, 1, 0, 0), 2, 4);
        pops::FillParams f;
        f.where = int16_t(where);
        f.scaleOrFx = 2;   // Volume
        f.type = 0;
        f.from = 30;
        uint32_t seed = 1;
        pops::fill(p, rect(0, 3, 0, 0), 2, f, 60, 0, [](void* c) { return ++*static_cast<uint32_t*>(c); }, &seed);
        if (where == 3) CHECK(isZ(fxAt(p, 2, 1), 4));   // No Fx: the Z step is not touched
        else CHECK(!isZ(fxAt(p, 2, 1), 4));             // Fx: it is the one step filled
        if (where == 2) CHECK_EQ(int(fxAt(p, 2, 0).type), 0);
    }
}

TEST(nudge_steps_rotates_whole_track_and_preserves_yend_across_slots) {
    Pattern p;
    pops::setLength(p, 8);
    p.tracks[0].steps[0].note = 60;
    p.tracks[0].steps[0].instrument = 1;
    p.tracks[0].steps[0].fx[0] = StepFx{uint8_t(ot::FxId::Volume), 80};
    p.tracks[0].steps[1].note = 62;
    p.tracks[0].steps[2].note = 64;
    p.tracks[0].steps[2].fx[0] = StepFx{uint8_t(ot::FxId::Panning), 40};
    p.tracks[0].steps[3].note = 65;
    p.tracks[0].steps[3].fx[0] = StepFx{uint8_t(ot::FxId::FilterLfo), 90};
    p.tracks[0].steps[3].fx[1] = StepFx{uint8_t(ot::FxId::TrackJump), 0};
    p.tracks[0].steps[5].note = 72;

    SelRect cursor{0, 0, 0, 0};
    CHECK(pops::nudgeSteps(p, cursor, 1));
    CHECK_EQ(p.tracks[0].steps[0].note, 65);
    CHECK_EQ(p.tracks[0].steps[0].fx[0].type, uint8_t(ot::FxId::FilterLfo));
    CHECK_EQ(p.tracks[0].steps[1].note, 60);
    CHECK_EQ(p.tracks[0].steps[1].instrument, 1);
    CHECK_EQ(p.tracks[0].steps[1].fx[0].type, uint8_t(ot::FxId::Volume));
    CHECK_EQ(p.tracks[0].steps[2].note, 62);
    CHECK_EQ(p.tracks[0].steps[3].note, 64);
    CHECK_EQ(p.tracks[0].steps[3].fx[0].type, uint8_t(ot::FxId::Panning));
    CHECK_EQ(p.tracks[0].steps[3].fx[1].type, uint8_t(ot::FxId::TrackJump));
    CHECK_EQ(p.tracks[0].steps[3].fx[1].value, 0);
    CHECK_EQ(p.tracks[0].steps[5].note, 72);

    CHECK(pops::nudgeSteps(p, cursor, -1));
    CHECK_EQ(p.tracks[0].steps[0].note, 60);
    CHECK_EQ(p.tracks[0].steps[3].note, 65);
    CHECK_EQ(p.tracks[0].steps[3].fx[1].type, uint8_t(ot::FxId::TrackJump));
}

TEST(nudge_steps_selection_and_noop_validation) {
    Pattern p;
    pops::setLength(p, 8);
    p.tracks[1].steps[2].note = 48;
    p.tracks[1].steps[3].note = 50;
    p.tracks[1].steps[4].note = 52;
    SelRect sel{2, 4, 1, 1};
    CHECK(pops::nudgeSteps(p, sel, -1));
    CHECK_EQ(p.tracks[1].steps[2].note, 50);
    CHECK_EQ(p.tracks[1].steps[3].note, 52);
    CHECK_EQ(p.tracks[1].steps[4].note, 48);
    CHECK(!pops::nudgeSteps(p, sel, 0));
    CHECK(!pops::nudgeSteps(p, SelRect{4, 2, 1, 1}, 1));
    p.tracks[2].steps[0].fx[0] = StepFx{uint8_t(ot::FxId::TrackJump), 0};
    CHECK(!pops::canNudgeSteps(p, SelRect{0, 0, 2, 2}, 1));
    CHECK(!pops::nudgeSteps(p, SelRect{0, 0, 2, 2}, 1));
}
TEST(fill_modular_generators_all_11_modes) {
    uint32_t seed = 42;
    { Pattern p; pops::FillParams f; f.where = 7; f.param[7] = 1; f.type = 1; f.from = 40; f.to = 100;
      pops::fill(p, rect(0, 15, 0, 2), 2, f, 0, 1, lcg, &seed);
      CHECK_EQ(p.tracks[0].steps[0].fx[0].value, 100); CHECK_EQ(p.tracks[0].steps[6].fx[0].value, 40);
      CHECK_EQ(p.tracks[1].steps[8].fx[0].value, 100); CHECK_EQ(p.tracks[2].steps[4].fx[0].value, 100); }
    { Pattern p; pops::FillParams f; f.where = 10; f.param[10] = 50; f.type = 0; f.from = 60;
      pops::fill(p, rect(0, 15, 0, 1), 0, f, 0, 1, lcg, &seed);
      for (int s = 0; s < 16; s += 2) CHECK((p.tracks[0].steps[s].note == 60) != (p.tracks[1].steps[s].note == 60)); }
    { Pattern p; pops::FillParams f; f.where = 11; f.param[11] = 0; f.type = 0; f.from = 48;
      pops::fill(p, rect(0, 31, 0, 0), 0, f, 0, 1, lcg, &seed);
      for (int s = 0; s < 16; ++s) CHECK_EQ(p.tracks[0].steps[s].note, p.tracks[0].steps[s + 16].note); }
    { Pattern p; p.tracks[0].steps[0].note = 60; p.tracks[0].steps[4].note = 60;
      pops::FillParams f; f.where = 12; f.param[12] = 2; f.type = 0; f.from = 64;
      pops::fill(p, rect(0, 15, 0, 2), 0, f, 0, 1, lcg, &seed);
      CHECK_EQ(p.tracks[1].steps[2].note, 64); CHECK_EQ(p.tracks[2].steps[4].note, 64); }
    { Pattern p; pops::FillParams f; f.where = 13; f.param[13] = 60; f.type = 0; f.from = 60;
      pops::fill(p, rect(0, 31, 0, 0), 0, f, 0, 1, lcg, &seed); std::vector<int> hits;
      for (int s = 0; s < 32; ++s) if (p.tracks[0].steps[s].note == 60) hits.push_back(s);
      CHECK(hits.size() >= 4); CHECK(hits[1] - hits[0] >= hits[2] - hits[1]); }
    { Pattern p; pops::FillParams f; f.where = 14; f.param[14] = 0; f.type = 0; f.from = 60;
      pops::fill(p, rect(0, 15, 0, 0), 0, f, 0, 1, lcg, &seed);
      CHECK_EQ(p.tracks[0].steps[0].note, 60); CHECK_EQ(p.tracks[0].steps[3].note, kNoteEmpty); CHECK_EQ(p.tracks[0].steps[4].note, 60); }
    { Pattern p; pops::FillParams f; f.where = 16; f.param[16] = 90; f.type = 0; f.from = 60;
      pops::fill(p, rect(0, 7, 0, 4), 0, f, 0, 1, lcg, &seed);
      CHECK_EQ(p.tracks[2].steps[0].note, 60); CHECK_EQ(p.tracks[1].steps[1].note, 60); CHECK_EQ(p.tracks[3].steps[1].note, 60);
      Pattern d; f.where = 17; f.param[17] = 1; f.type = 0; f.from = 60;
      pops::fill(d, rect(0, 7, 0, 2), 0, f, 0, 1, lcg, &seed);
      CHECK_EQ(d.tracks[0].steps[1].note, kNoteEmpty); CHECK_EQ(d.tracks[0].steps[2].note, 60); CHECK_EQ(d.tracks[1].steps[4].note, 60); CHECK_EQ(d.tracks[2].steps[0].note, 60); }
}

namespace {
struct ScriptedRandom {
    std::vector<uint32_t> values;
    size_t next = 0;
};

uint32_t scriptedRandom(void* ctx) {
    auto& rng = *static_cast<ScriptedRandom*>(ctx);
    if (rng.next >= rng.values.size()) {
        CHECK(false);
        return 0;
    }
    return rng.values[rng.next++];
}

uint32_t zeroRandom(void*) { return 0; }

struct GridStorage : MemStorage {
    bool failOpen = false;
    bool failSeek = false;
    bool failRead = false;
    uint32_t maxRead = 96;
    int opens = 0;
    int reads = 0;
    int seeks = 0;
    int closes = 0;

    Handle open(const char* path, OpenMode mode) override {
        ++opens;
        return failOpen ? -1 : MemStorage::open(path, mode);
    }
    int32_t read(Handle h, void* dst, uint32_t len) override {
        ++reads;
        if (failRead) return -1;
        return MemStorage::read(h, dst, len < maxRead ? len : maxRead);
    }
    bool seek(Handle h, uint32_t pos) override {
        ++seeks;
        return !failSeek && MemStorage::seek(h, pos);
    }
    void close(Handle h) override {
        ++closes;
        MemStorage::close(h);
    }
};

struct Generated {
    std::array<uint16_t, kStepCount> hits{};
    std::array<uint16_t, kStepCount> accents{};
};

Generated generate(const Pattern& p, const SelRect& r, int mode, int param,
                   pops::RandFn random = zeroRandom, void* randomCtx = nullptr) {
    Generated result;
    pops::GenContext ctx{p, r, 0, r.rows(), r.t1 - r.t0 + 1, mode, param,
                         0, 0, random, randomCtx, nullptr, result.hits.data(), result.accents.data()};
    const auto* desc = pops::fillGenDesc(mode);
    if (desc && desc->fn) desc->fn(ctx);
    else CHECK(false);
    return result;
}

bool member(int n, const std::initializer_list<int>& values) {
    for (int v : values) if (n == v) return true;
    return false;
}
}  // namespace

TEST(fill_grids_sd_offload_and_conditional_fallback) {
    constexpr const char* kPath = "/System/grids_nodes.bin";
    auto fillGrid = [](Pattern& p, IStorage* storage, int node = 2) {
        pops::FillParams f;
        f.where = 7;
        f.param[7] = int16_t(node);
        f.type = 0;
        f.from = 60;
        pops::fill(p, rect(0, 31, 0, 0), 0, f, 0, 1, zeroRandom, nullptr, storage);
    };
    auto checkDefaultNode = [&](IStorage* storage) {
        Pattern p;
        fillGrid(p, storage);
        CHECK_EQ(p.tracks[0].steps[0].note, 60);
        CHECK_EQ(p.tracks[0].steps[2].note, kNoteEmpty);
    };

    // A: no storage is supplied.
    checkDefaultNode(nullptr);

    // B: the file cannot be opened.
    GridStorage missing;
    missing.failOpen = true;
    checkDefaultNode(&missing);
    CHECK_EQ(missing.opens, 1);
    CHECK_EQ(missing.closes, 0);

    // C: a truncated file is rejected and the opened handle is closed.
    GridStorage shortFile;
    shortFile.files[kPath] = std::vector<uint8_t>(2399, 0);
    checkDefaultNode(&shortFile);
    CHECK_EQ(shortFile.closes, 1);
    CHECK_EQ(shortFile.seeks, 0);

    // D: failed seek falls back and still closes the handle.
    GridStorage seekFailure;
    seekFailure.files[kPath] = std::vector<uint8_t>(2400, 0);
    seekFailure.failSeek = true;
    checkDefaultNode(&seekFailure);
    CHECK_EQ(seekFailure.closes, 1);

    // E: a read error falls back and still closes the handle.
    GridStorage readFailure;
    readFailure.files[kPath] = std::vector<uint8_t>(2400, 0);
    readFailure.failRead = true;
    checkDefaultNode(&readFailure);
    CHECK_EQ(readFailure.closes, 1);

    // F: short successful reads are accumulated to the complete node.
    GridStorage partial;
    partial.files[kPath] = std::vector<uint8_t>(2400, 0);
    partial.files[kPath][96 + 3] = 255;
    partial.maxRead = 24;
    Pattern partialPattern;
    fillGrid(partialPattern, &partial);
    CHECK_EQ(partialPattern.tracks[0].steps[0].note, kNoteEmpty);
    CHECK_EQ(partialPattern.tracks[0].steps[3].note, 60);
    CHECK_EQ(partial.reads, 4);
    CHECK_EQ(partial.closes, 1);

    // G: node 25 uses the last valid 96-byte offset in the asset.
    GridStorage lastNode;
    lastNode.files[kPath] = std::vector<uint8_t>(2400, 0);
    lastNode.files[kPath][24 * 96 + 4] = 255;
    Pattern lastPattern;
    fillGrid(lastPattern, &lastNode, 25);
    CHECK_EQ(lastPattern.tracks[0].steps[0].note, kNoteEmpty);
    CHECK_EQ(lastPattern.tracks[0].steps[4].note, 60);
    CHECK_EQ(lastNode.closes, 1);
}

TEST(fill_descriptor_bounds_and_grids_channels) {
    CHECK_EQ(pops::fillWhereCount(), 18);
    for (int mode : {-100, -1, 18, 19, 100}) CHECK(pops::fillGenDesc(mode) == nullptr);
    for (int mode = 0; mode <= 17; ++mode) {
        const auto* d = pops::fillGenDesc(mode);
        CHECK(d != nullptr);
        if (!d) continue;
        CHECK_EQ(d->fn != nullptr, mode >= 7);
        CHECK(d->paramMin <= d->paramDefault && d->paramDefault <= d->paramMax);
    }
    Pattern p;
    for (int mode = 7; mode <= 9; ++mode) {
        const Generated one = generate(p, rect(0, 63, 0, 0), mode, 1);
        const Generated rotated = generate(p, rect(0, 63, 2, 4), mode, 1);
        const Generated twoTracks = generate(p, rect(0, 63, 0, 1), mode, 1);
        for (int row = 0; row < 32; ++row) {
            const bool hit = mode == 7 ? member(row, {0, 6, 12, 16, 18, 20, 24, 28})
                           : mode == 8 ? member(row, {0, 2, 6, 8, 14, 18, 22, 24, 28})
                                       : row % 2 == 0;
            const bool accent = mode == 7 ? member(row, {0, 12})
                              : mode == 8 ? member(row, {8, 24})
                                          : member(row, {4, 12, 20, 28});
            CHECK_EQ(one.hits[row], hit ? 1 : 0);
            CHECK_EQ(one.accents[row], accent ? 1 : 0);
            CHECK_EQ(one.hits[row], one.hits[row + 32]);
            CHECK_EQ(one.accents[row], one.accents[row + 32]);
            for (int ti = 0; ti < 2; ++ti) {
                const Generated channel = generate(p, rect(0, 63, 0, 0), 7 + (mode - 7 + ti) % 3, 1);
                CHECK_EQ((twoTracks.hits[row] >> ti) & 1, channel.hits[row]);
                CHECK_EQ((twoTracks.accents[row] >> ti) & 1, channel.accents[row]);
            }
            for (int ti = 0; ti < 3; ++ti) {
                const Generated channel = generate(p, rect(0, 63, 0, 0), 7 + (mode - 7 + ti) % 3, 1);
                CHECK_EQ((rotated.hits[row] >> ti) & 1, channel.hits[row]);
                CHECK_EQ((rotated.accents[row] >> ti) & 1, channel.accents[row]);
            }
        }
    }
    pops::FillParams f;
    f.where = 8; f.param[8] = 1; f.type = 1; f.from = 30; f.to = 90; f.scaleOrFx = 2;
    pops::fill(p, rect(0, 63, 0, 0), 2, f, 0, 1, zeroRandom, nullptr);
    CHECK_EQ(p.tracks[0].steps[8].fx[0].value, 90);
    CHECK_EQ(p.tracks[0].steps[40].fx[0].value, 90);
    CHECK_EQ(p.tracks[0].steps[2].fx[0].value, 30);
    Pattern threshold;
    MemStorage threshSd;
    auto& nodeBin = threshSd.files["/System/grids_nodes.bin"];
    nodeBin.resize(2400, 0);
    nodeBin[96 + 64 + 12] = 191;
    nodeBin[96 + 64 + 28] = 223;
    f.where = 9; f.param[9] = 2;
    pops::fill(threshold, rect(0, 31, 0, 0), 2, f, 0, 1, zeroRandom, nullptr, &threshSd);
    CHECK_EQ(threshold.tracks[0].steps[12].fx[0].value, 30);  // weight 191
    CHECK_EQ(threshold.tracks[0].steps[28].fx[0].value, 90);  // weight 223
}

TEST(fill_bernoulli_controlled_routing_and_fallback) {
    Pattern p;
    p.tracks[2].steps[4].note = 60;
    p.tracks[2].steps[6].note = 61;
    p.tracks[2].steps[8].note = 62;
    ScriptedRandom rng{{49, 50, 1, 99, 0}};
    const Generated g = generate(p, rect(3, 10, 2, 4), 10, 50, scriptedRandom, &rng);
    const uint16_t expected[] = {0, 1, 0, 4, 0, 2, 0, 0};
    for (int row = 0; row < 8; ++row) {
        CHECK_EQ(g.hits[row], expected[row]);
        CHECK(__builtin_popcount(unsigned(g.hits[row])) <= 1);
    }
    CHECK_EQ(rng.next, rng.values.size());
    Pattern empty;
    ScriptedRandom fallback{{0, 99, 0, 0, 99, 1}};
    const Generated e = generate(empty, rect(0, 7, 0, 2), 10, 50, scriptedRandom, &fallback);
    const uint16_t fallbackExpected[] = {1, 0, 2, 0, 1, 0, 4, 0};
    for (int row = 0; row < 8; ++row) CHECK_EQ(e.hits[row], fallbackExpected[row]);
    CHECK_EQ(fallback.next, fallback.values.size());
}

TEST(fill_turing_seed_repeat_and_mutation) {
    Pattern p;
    const Generated locked = generate(p, rect(0, 47, 0, 0), 11, 0);
    ScriptedRandom rng;
    rng.values.push_back(0);
    for (int row = 0; row < 32; ++row) rng.values.push_back(row % 2 == 0 ? 49 : 50);
    const Generated mutated = generate(p, rect(0, 31, 0, 0), 11, 50, scriptedRandom, &rng);
    int density = 0, differences = 0;
    for (int row = 0; row < 16; ++row) {
        density += locked.hits[row] != 0;
        CHECK_EQ(locked.hits[row], locked.hits[row + 16]);
        CHECK_EQ(locked.hits[row], locked.hits[row + 32]);
        CHECK_EQ(locked.hits[row], mutated.hits[row]);
        CHECK_EQ(mutated.hits[row + 16], locked.hits[row] ^ (row % 2 == 0 ? 1 : 0));
        differences += locked.hits[row + 16] != mutated.hits[row + 16];
    }
    CHECK(density >= 4);
    CHECK_EQ(differences, 8);
    CHECK_EQ(rng.next, rng.values.size());
}

TEST(fill_shift_register_echo_cascade_and_empty_fallback) {
    Pattern p;
    p.tracks[0].steps[0].note = 48;
    p.tracks[0].steps[10].note = 49;
    pops::FillParams f;
    f.where = 12; f.param[12] = 3; f.from = 60;
    pops::fill(p, rect(0, 15, 0, 0), 0, f, 0, 1, zeroRandom, nullptr);
    CHECK_EQ(p.tracks[0].steps[0].note, 48);
    CHECK_EQ(p.tracks[0].steps[3].note, 60);
    CHECK_EQ(p.tracks[0].steps[6].note, 60);
    CHECK_EQ(p.tracks[0].steps[9].note, kNoteEmpty);
    CHECK_EQ(p.tracks[0].steps[10].note, 49);
    CHECK_EQ(p.tracks[0].steps[13].note, 60);
    Pattern source;
    source.tracks[1].steps[2].note = 50;
    const Generated cascade = generate(source, rect(0, 11, 1, 3), 12, 3);
    for (int row = 0; row < 12; ++row)
        CHECK_EQ(cascade.hits[row], row == 2 ? 1 : row == 5 ? 2 : row == 8 ? 4 : 0);
    Pattern empty;
    const Generated fallback = generate(empty, rect(0, 11, 0, 2), 12, 2);
    const uint16_t expected[] = {1, 0, 2, 0, 5, 0, 2, 0, 5, 0, 2, 0};
    for (int row = 0; row < 12; ++row) CHECK_EQ(fallback.hits[row], expected[row]);
}

TEST(fill_bounce_short_and_long_decay_stops) {
    Pattern p;
    for (int length : {8, 64}) {
        const Generated g = generate(p, rect(0, length - 1, 0, 0), 13, 50);
        const int shortHits[] = {0, 2, 3};
        const int longHits[] = {0, 16, 24, 28, 30, 31};
        for (int row = 0; row < length; ++row) {
            bool hit = false;
            if (length == 8) for (int s : shortHits) hit |= row == s;
            else for (int s : longHits) hit |= row == s;
            CHECK_EQ(g.hits[row], hit ? 1 : 0);
        }
        const Generated fast = generate(p, rect(0, 7, 0, 0), 13, 10);
        CHECK_EQ(fast.hits[0], 1);
        for (int row = 1; row < 8; ++row) CHECK_EQ(fast.hits[row], 0);
    }
}

TEST(fill_bounce_writes_substep_micromove_timing) {
    Pattern p;
    pops::FillParams f;
    f.where = 13; f.param[13] = 70; f.type = 0; f.from = 60;
    pops::fill(p, rect(0, 15, 0, 0), 0, f, 0, 1, zeroRandom, nullptr);
    CHECK_EQ(p.tracks[0].steps[0].note, 60);
    CHECK(!p.tracks[0].steps[0].fx[0].used());
    CHECK(!p.tracks[0].steps[0].fx[1].used());
    CHECK_EQ(p.tracks[0].steps[4].note, 60);
    CHECK_EQ(p.tracks[0].steps[4].fx[0].type, uint8_t(FxId::Volume));
    CHECK_EQ(p.tracks[0].steps[4].fx[0].value, 70);
    CHECK(!p.tracks[0].steps[4].fx[1].used());
    CHECK_EQ(p.tracks[0].steps[6].note, 60);
    CHECK_EQ(p.tracks[0].steps[6].fx[0].type, uint8_t(FxId::MicroMove));
    CHECK_EQ(p.tracks[0].steps[6].fx[0].value, 80);
    CHECK_EQ(p.tracks[0].steps[6].fx[1].type, uint8_t(FxId::Volume));
    CHECK_EQ(p.tracks[0].steps[6].fx[1].value, 49);
    CHECK_EQ(p.tracks[0].steps[8].note, 60);
    CHECK_EQ(p.tracks[0].steps[8].fx[0].type, uint8_t(FxId::MicroMove));
    CHECK_EQ(p.tracks[0].steps[8].fx[0].value, 76);
    CHECK_EQ(p.tracks[0].steps[8].fx[1].type, uint8_t(FxId::Volume));
    CHECK_EQ(p.tracks[0].steps[8].fx[1].value, 34);
    CHECK_EQ(p.tracks[0].steps[10].fx[1].value, 24);
    CHECK_EQ(p.tracks[0].steps[11].fx[1].value, 17);
    CHECK_EQ(p.tracks[0].steps[12].fx[0].type, uint8_t(FxId::Volume));
    CHECK_EQ(p.tracks[0].steps[12].fx[0].value, 12);
    CHECK(!p.tracks[0].steps[12].fx[1].used());
    CHECK_EQ(p.tracks[0].steps[13].note, kNoteEmpty);
    CHECK_EQ(p.tracks[0].steps[7].note, kNoteEmpty);
}

TEST(fill_bounce_volume_reaches_one) {
    Pattern p;
    pops::FillParams f;
    f.where = 13; f.param[13] = 11; f.from = 60;
    pops::fill(p, rect(0, 127, 0, 0), 0, f, 0, 1, zeroRandom, nullptr);
    CHECK_EQ(p.tracks[0].steps[35].note, 60);
    CHECK_EQ(p.tracks[0].steps[35].fx[0].type, uint8_t(FxId::MicroMove));
    CHECK_EQ(p.tracks[0].steps[35].fx[0].value, 52);
    CHECK_EQ(p.tracks[0].steps[35].fx[1].type, uint8_t(FxId::Volume));
    CHECK_EQ(p.tracks[0].steps[35].fx[1].value, 1);
    CHECK_EQ(p.tracks[0].steps[36].note, kNoteEmpty);
}

TEST(fill_bounce_preserves_occupied_fx_slots) {
    Pattern p;
    const StepFx volume{uint8_t(FxId::Volume), 70};
    p.tracks[0].steps[4].fx[1] = volume;
    p.tracks[0].steps[6].fx[0] = volume;
    p.tracks[0].steps[8].fx[0] = volume;
    p.tracks[0].steps[8].fx[1] = volume;
    pops::FillParams f;
    f.where = 13; f.param[13] = 70; f.from = 60;
    pops::fill(p, rect(0, 15, 0, 0), 0, f, 0, 1, zeroRandom, nullptr);
    CHECK_EQ(p.tracks[0].steps[4].fx[0].type, uint8_t(FxId::Volume));
    CHECK_EQ(p.tracks[0].steps[4].fx[0].value, 70);
    CHECK_EQ(p.tracks[0].steps[4].fx[1].type, volume.type);
    CHECK_EQ(p.tracks[0].steps[4].fx[1].value, volume.value);
    CHECK_EQ(p.tracks[0].steps[6].fx[0].type, volume.type);
    CHECK_EQ(p.tracks[0].steps[6].fx[0].value, volume.value);
    CHECK_EQ(p.tracks[0].steps[6].fx[1].type, uint8_t(FxId::MicroMove));
    CHECK_EQ(p.tracks[0].steps[6].fx[1].value, 80);
    CHECK_EQ(p.tracks[0].steps[8].note, 60);
    for (const StepFx& fx : p.tracks[0].steps[8].fx) {
        CHECK_EQ(fx.type, volume.type);
        CHECK_EQ(fx.value, volume.value);
    }
}

TEST(fill_bounce_multitrack_and_fx_column) {
    Pattern p;
    pops::FillParams f;
    f.where = 13; f.param[13] = 70; f.from = 60;
    pops::fill(p, rect(2, 17, 1, 3), 0, f, 0, 1, zeroRandom, nullptr);
    CHECK_EQ(p.tracks[3].steps[8].note, 60);
    CHECK_EQ(p.tracks[3].steps[8].fx[0].type, uint8_t(FxId::MicroMove));
    CHECK_EQ(p.tracks[3].steps[8].fx[0].value, 80);
    CHECK_EQ(p.tracks[3].steps[8].fx[1].type, uint8_t(FxId::Volume));
    CHECK_EQ(p.tracks[3].steps[8].fx[1].value, 49);
    CHECK_EQ(p.tracks[1].steps[8].note, kNoteEmpty);

    Pattern range;
    f.type = 1; f.from = 60; f.to = 75;
    pops::fill(range, rect(0, 15, 0, 0), 0, f, 0, 1, zeroRandom, nullptr);
    CHECK_EQ(range.tracks[0].steps[6].note, 66);
    CHECK_EQ(range.tracks[0].steps[6].fx[1].type, uint8_t(FxId::Volume));
    CHECK_EQ(range.tracks[0].steps[6].fx[1].value, 49);

    Pattern instrument;
    pops::fill(instrument, rect(0, 15, 0, 0), 1, f, 0, 1, zeroRandom, nullptr);
    CHECK(!instrument.tracks[0].steps[6].fx[0].used());
    CHECK(!instrument.tracks[0].steps[6].fx[1].used());

    const StepFx volume{uint8_t(FxId::Volume), 70};
    f.type = 0; f.from = 60;
    f.scaleOrFx = int16_t(pops::fxOrderIndex(volume.type));
    for (int col : {2, 3}) {
        Pattern effects;
        const int slot = col - 2;
        effects.tracks[0].steps[6].fx[1 - slot] = volume;
        pops::fill(effects, rect(0, 15, 0, 0), col, f, 0, 1, zeroRandom, nullptr);
        CHECK_EQ(effects.tracks[0].steps[6].fx[slot].type, volume.type);
        CHECK_EQ(effects.tracks[0].steps[6].fx[slot].value, 60);
        CHECK_EQ(effects.tracks[0].steps[6].fx[1 - slot].type, volume.type);
        CHECK_EQ(effects.tracks[0].steps[6].fx[1 - slot].value, volume.value);
    }
}

TEST(fill_fibonacci_and_prime_offsets_and_track_phase) {
    Pattern p;
    for (int mode : {14, 15}) {
        const Generated g = generate(p, rect(4, 35, 3, 5), mode, 3);
        for (int row = 0; row < 32; ++row) for (int ti = 0; ti < 3; ++ti) {
            const int n = row + 1 + 3 + ti;
            const bool expected = mode == 14
                ? member(n, {1, 2, 3, 5, 8, 13, 21, 34})
                : member(n, {2, 3, 5, 7, 11, 13, 17, 19, 23, 29, 31, 37});
            CHECK_EQ((g.hits[row] >> ti) & 1, expected ? 1 : 0);
        }
    }
}

TEST(fill_automata_rules_and_eight_cell_wrap) {
    Pattern p;
    const Generated zero = generate(p, rect(0, 15, 0, 0), 16, 0);
    const Generated full = generate(p, rect(0, 15, 0, 9), 16, 255);
    for (int row = 0; row < 16; ++row) {
        CHECK_EQ(zero.hits[row], row == 0 ? 1 : 0);
        CHECK_EQ(full.hits[row], row == 0 ? 32 : 1023);
    }
    // Rule 30 on an eight-cell ring seeded at bit 0, calculated independently.
    const uint8_t states[] = {0x01, 0x83, 0xc4, 0x6f, 0x21, 0xf3, 0x1c, 0x26};
    const Generated ring = generate(p, rect(0, 7, 0, 7), 16, 30);
    const Generated single = generate(p, rect(0, 7, 0, 0), 16, 30);
    // Eight selected tracks seed bit 4; rotate the independently seeded ring.
    for (int row = 0; row < 8; ++row) {
        const uint8_t rotated = uint8_t((states[row] << 4) | (states[row] >> 4));
        CHECK_EQ(ring.hits[row], rotated);
        CHECK_EQ(single.hits[row], states[row] & 1);
    }
}

TEST(fill_clock_dividers_all_modes_and_track_counts) {
    Pattern p;
    const int bin[] = {2, 4, 8, 16, 32, 64, 128, 256};
    const int prime[] = {2, 3, 5, 7, 11, 13, 17, 19};
    for (int tracks : {1, 10}) for (int mode : {1, 2, 3}) {
        const Generated g = generate(p, rect(0, 63, 2, tracks + 1), 17, mode);
        for (int row = 0; row < 64; ++row) for (int ti = 0; ti < tracks; ++ti) {
            const int phase = mode == 3 ? (tracks == 1 ? (row / 4) % 8 : (row / 4) % tracks) : 0;
            const int div = mode == 2 ? prime[(ti + phase) % 8] : bin[(ti + phase) % 8];
            CHECK_EQ((g.hits[row] >> ti) & 1, row % div == 0 ? 1 : 0);
        }
    }
}

TEST(nudge_track_boundaries_and_yend_in_subselection) {
    Pattern p;
    pops::setLength(p, 8);
    p.tracks[0].lastStep = 0;
    p.tracks[0].steps[0].note = 40;
    CHECK(!pops::canNudgeSteps(p, rect(0, 0, 0, 0), 1));
    CHECK(!pops::nudgeSteps(p, rect(0, 0, 0, 0), 1));
    p.tracks[1].lastStep = 3;
    p.tracks[2].lastStep = 5;
    for (int t = 1; t <= 2; ++t)
        for (int row = 0; row <= p.tracks[t].lastStep; ++row)
            p.tracks[t].steps[row].note = int8_t(50 + row);
    CHECK(pops::nudgeSteps(p, rect(0, 0, 0, 2), 1));
    CHECK_EQ(p.tracks[0].steps[0].note, 40);
    CHECK_EQ(p.tracks[1].steps[0].note, 53);
    CHECK_EQ(p.tracks[2].steps[0].note, 55);
    CHECK_EQ(p.tracks[1].steps[3].note, 52);
    CHECK_EQ(p.tracks[2].steps[5].note, 54);

    p.tracks[1].steps[2].fx[0] = StepFx{uint8_t(FxId::TrackJump), 0};
    p.tracks[1].steps[2].fx[1] = StepFx{uint8_t(FxId::Volume), 70};
    CHECK(pops::nudgeSteps(p, rect(1, 3, 1, 1), 1));
    CHECK_EQ(p.tracks[1].steps[3].fx[0].type, uint8_t(FxId::TrackJump));
    CHECK_EQ(p.tracks[1].steps[3].fx[0].value, 0);
    CHECK_EQ(p.tracks[1].steps[3].fx[1].type, uint8_t(FxId::Volume));
    CHECK_EQ(p.tracks[1].steps[3].fx[1].value, 70);
}
