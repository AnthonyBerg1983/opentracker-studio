#include "app/pattern_ops.h"

#include <cmath>
#include <cstring>

#include "sequencer/seq_tables.h"
#include "ui/notes.h"

namespace ot {
namespace pops {

namespace {
int clampi(int v, int lo, int hi) { return v < lo ? lo : (v > hi ? hi : v); }

// Clear selected columns of one step (spec 06 §1.11 Delete modes).
void clearCols(Step& s, ColMode m) {
    switch (m) {
        case ColMode::All:
            s.clear();
            break;
        case ColMode::Pattern:
            break;
        case ColMode::Note:
            // Note clear also drops instrument and Fx types for sample instruments or special notes.
            if (isSampleInstrument(s.instrument) || s.note < 0) {
                s.instrument = 0;
                s.fx[0].clearType();
                s.fx[1].clearType();
            }
            s.note = kNoteEmpty;
            break;
        case ColMode::Instr:
            s.note = kNoteEmpty;
            s.instrument = 0;
            break;
        case ColMode::Fx2:
            s.fx[1].clearType();
            break;
        case ColMode::Fx1:
            s.fx[0].clearType();
            break;
    }
}

void copyCols(Step& d, const Step& s, ColMode m, uint8_t curInstr) {
    switch (m) {
        case ColMode::All:
        case ColMode::Pattern:
            d = s;
            break;
        case ColMode::Note:
            d.note = s.note;
            d.instrument = curInstr;
            break;
        case ColMode::Instr:
            d.note = s.note;
            d.instrument = s.instrument;
            break;
        case ColMode::Fx2:
            d.fx[1] = s.fx[1];
            break;
        case ColMode::Fx1:
            d.fx[0] = s.fx[0];
            break;
    }
}

void swapCols(Step& a, Step& b, ColMode m) {
    Step ta = a, tb = b;
    switch (m) {
        case ColMode::All:
        case ColMode::Pattern:
            a = tb;
            b = ta;
            break;
        case ColMode::Note:
        case ColMode::Instr:
            a.note = tb.note;
            a.instrument = tb.instrument;
            b.note = ta.note;
            b.instrument = ta.instrument;
            break;
        case ColMode::Fx2:
            a.fx[1] = tb.fx[1];
            b.fx[1] = ta.fx[1];
            break;
        case ColMode::Fx1:
            a.fx[0] = tb.fx[0];
            b.fx[0] = ta.fx[0];
            break;
    }
}

bool validRect(const SelRect& r) { return r.t0 >= 0 && r.t1 < kTrackCount && r.s0 >= 0 && r.s1 < kStepCount; }
}  // namespace

int length(const Pattern& p) { return p.tracks[0].length(); }

void setLength(Pattern& p, int len) {
    len = clampi(len, 1, kStepCount);
    for (auto& t : p.tracks) t.lastStep = uint8_t(len - 1);
}

uint8_t mapInstrument(int track, int instr) {
    // 2.x synth slots 64..66 play on any of the 16 tracks (Tracker Mini).
    if (instr >= 0 && isSynthInstrument(uint8_t(instr))) return uint8_t(instr);
    if (isMidiTrack(track)) return (instr >= kFirstMidiInstrument && instr < kInstrumentCount) ? uint8_t(instr) : 48;
    return (instr >= 0 && instr < kInstrumentCount) ? uint8_t(instr) : 0;
}

void clearRect(Pattern& p, const SelRect& r, ColMode m) {
    if (!validRect(r)) return;
    for (int t = r.t0; t <= r.t1; ++t)
        for (int s = r.s0; s <= r.s1; ++s) clearCols(p.tracks[t].steps[s], m);
}

void insertRows(Pattern& p, const SelRect& r) {
    // spec 06 §1.4 Insert: steps start..126 shift down, 127 lost, start emptied.
    if (!validRect(r)) return;
    for (int t = r.t0; t <= r.t1; ++t) {
        Step* st = p.tracks[t].steps;
        for (int s = kStepCount - 1; s > r.s0; --s) st[s] = st[s - 1];
        st[r.s0].clear();
        st[r.s0].fx[0].value = st[r.s0].fx[1].value = 0;
    }
}

bool backspaceRows(Pattern& p, const SelRect& r) {
    // spec 06 §1.4 Shift+Delete (backspace): requires start > 0; the rows
    // below pull up by one (to len-1), the last step is cleared and the
    // cursor moves up. OpenTracker reads this as removing the row above the
    // start row, like a text backspace.
    if (!validRect(r) || r.s0 <= 0) return false;
    const int len = length(p);
    for (int t = r.t0; t <= r.t1; ++t) {
        Step* st = p.tracks[t].steps;
        for (int s = r.s0 - 1; s < len - 1; ++s) st[s] = st[s + 1];
        st[len - 1] = Step{};
    }
    return true;
}

void paste(Pattern& dst, const Pattern& clip, const SelRect& src, int dstStep, int dstTrack, ColMode m,
           uint8_t curInstr) {
    // spec 06 §1.11 Paste.
    if (m == ColMode::Pattern) {
        dst = clip;
        return;
    }
    for (int ti = 0; ti <= src.t1 - src.t0; ++ti) {
        const int dt = dstTrack + ti;
        if (dt >= kTrackCount) break;   // 2.x: 16 tracks (2x-01 §2.5)
        const int dlen = dst.tracks[dt].length();
        for (int si = 0; si <= src.s1 - src.s0; ++si) {
            const int ds = dstStep + si;
            if (ds >= kStepCount || ds >= dlen) break;
            Step& d = dst.tracks[dt].steps[ds];
            const Step& s = clip.tracks[src.t0 + ti].steps[src.s0 + si];
            clearCols(d, m);
            copyCols(d, s, m, curInstr);
            if (isMidiTrack(dt) && isSampleInstrument(d.instrument)) {
                if (d.note >= 0) d.note = kNoteEmpty;
                d.instrument = 0;
            }
        }
    }
}

void pasteFxColumn(Pattern& dst, const Pattern& clip, const SelRect& src, int dstStep, int dstTrack, int fromFx, int toFx) {
    for (int ti = 0; ti <= src.t1 - src.t0 && dstTrack + ti < kTrackCount; ++ti) {
        const int dlen = dst.tracks[dstTrack + ti].length();
        for (int si = 0; si <= src.s1 - src.s0; ++si) {
            const int ds = dstStep + si;
            if (ds >= kStepCount || ds >= dlen) break;
            dst.tracks[dstTrack + ti].steps[ds].fx[toFx] = clip.tracks[src.t0 + ti].steps[src.s0 + si].fx[fromFx];
        }
    }
}

void invert(Pattern& p, const SelRect& r, ColMode m) {
    if (!validRect(r)) return;
    for (int t = r.t0; t <= r.t1; ++t)
        for (int a = r.s0, b = r.s1; a < b; ++a, --b) swapCols(p.tracks[t].steps[a], p.tracks[t].steps[b], m);
}

bool duplicate(Pattern& p) {
    const int len = length(p);
    if (len > 64) return false;
    for (auto& tr : p.tracks)
        for (int s = 0; s < len; ++s) tr.steps[len + s] = tr.steps[s];
    setLength(p, 2 * len);
    return true;
}

bool expand(Pattern& p) {
    const int len = length(p);
    if (len > 64) return false;
    for (auto& tr : p.tracks) {
        for (int s = len - 1; s >= 0; --s) {
            tr.steps[2 * s] = tr.steps[s];
            tr.steps[2 * s + 1] = Step{};
        }
    }
    setLength(p, 2 * len);
    return true;
}

bool shrink(Pattern& p) {
    const int len = length(p);
    if (len <= 1) return false;
    const int nl = ((len - 1) >> 1) + 1;
    for (auto& tr : p.tracks) {
        for (int s = 0; s < nl; ++s) tr.steps[s] = tr.steps[2 * s];
        for (int s = nl; s < len; ++s) tr.steps[s] = Step{};
    }
    setLength(p, nl);
    return true;
}

static bool trackNudgeRange(const Track& tr, const SelRect& r, int& s0, int& s1, int& yendStep) {
    yendStep = -1;
    int last = int(tr.lastStep);
    if (last < 0) return false;
    if (last >= kStepCount) last = kStepCount - 1;
    if (r.s1 > r.s0) {
        if (r.s0 < 0 || r.s0 > last) return false;
        s0 = r.s0;
        s1 = r.s1 > last ? last : r.s1;
    } else {
        if (r.s0 < 0 || r.s0 >= kStepCount) return false;
        s0 = 0;
        s1 = last;
        for (int s = 0; s <= last; ++s) {
            const Step& st = tr.steps[s];
            if ((st.fx[0].type == uint8_t(ot::FxId::TrackJump) && st.fx[0].value == 0) ||
                (st.fx[1].type == uint8_t(ot::FxId::TrackJump) && st.fx[1].value == 0)) {
                yendStep = s;
                s1 = s;
                break;
            }
        }
    }
    return s1 > s0;
}

bool canNudgeSteps(const Pattern& p, const SelRect& r, int delta) {
    if (delta == 0 || r.t1 < r.t0 || r.s1 < r.s0) return false;
    const int t0 = r.t0 < 0 ? 0 : r.t0;
    const int t1 = r.t1 >= kTrackCount ? kTrackCount - 1 : r.t1;
    if (t0 > t1) return false;
    for (int t = t0; t <= t1; ++t) {
        int s0 = 0, s1 = 0, yendStep = -1;
        if (trackNudgeRange(p.tracks[t], r, s0, s1, yendStep)) return true;
    }
    return false;
}

bool nudgeSteps(Pattern& p, const SelRect& r, int delta) {
    if (delta == 0 || r.t1 < r.t0 || r.s1 < r.s0) return false;
    const int dir = delta > 0 ? 1 : -1;
    const int t0 = r.t0 < 0 ? 0 : r.t0;
    const int t1 = r.t1 >= kTrackCount ? kTrackCount - 1 : r.t1;
    if (t0 > t1) return false;
    bool movedAny = false;
    for (int t = t0; t <= t1; ++t) {
        Track& tr = p.tracks[t];
        int s0 = 0, s1 = 0, yendStep = -1;
        if (!trackNudgeRange(tr, r, s0, s1, yendStep)) continue;
        movedAny = true;
        if (dir > 0) {
            const Step saved = tr.steps[s1];
            for (int s = s1; s > s0; --s) tr.steps[s] = tr.steps[s - 1];
            tr.steps[s0] = saved;
        } else {
            const Step saved = tr.steps[s0];
            for (int s = s0; s < s1; ++s) tr.steps[s] = tr.steps[s + 1];
            tr.steps[s1] = saved;
        }
        if (yendStep == s1) {
            const int movedTo = dir > 0 ? s0 : (s1 - 1);
            int origSlot = -1;
            ot::StepFx yendFx{uint8_t(ot::FxId::TrackJump), 0};
            for (int slot = 0; slot < 2; ++slot) {
                if (tr.steps[movedTo].fx[slot].type == uint8_t(ot::FxId::TrackJump) && tr.steps[movedTo].fx[slot].value == 0) {
                    origSlot = slot;
                    yendFx = tr.steps[movedTo].fx[slot];
                    tr.steps[movedTo].fx[slot] = ot::StepFx{};
                    break;
                }
            }
            if (origSlot >= 0) {
                ot::Step& dst = tr.steps[s1];
                if (dst.fx[origSlot].type == uint8_t(ot::FxId::None)) {
                    dst.fx[origSlot] = yendFx;
                } else if (dst.fx[1 - origSlot].type == uint8_t(ot::FxId::None)) {
                    dst.fx[1 - origSlot] = yendFx;
                } else {
                    tr.steps[movedTo].fx[origSlot] = dst.fx[1 - origSlot];
                    dst.fx[1 - origSlot] = yendFx;
                }
            }
        }
    }
    return movedAny;
}

void writeNote(Pattern& p, const SelRect& r, int note, uint8_t curInstr) {
    // spec 06 §1.6 Note column (0x133f0).
    if (!validRect(r)) return;
    if (note > 127) note = 60;
    if (r.single()) {
        Step& s = p.tracks[r.t0].steps[r.s0];
        if (emptyNote(s.note)) s.instrument = mapInstrument(r.t0, curInstr);
        s.note = int8_t(note);
        return;
    }
    for (int t = r.t0; t <= r.t1; ++t)
        for (int s = r.s0; s <= r.s1; ++s) {
            Step& st = p.tracks[t].steps[s];
            if (st.note != kNoteEmpty) st.note = int8_t(note);
        }
}

void writeInstrument(Pattern& p, const SelRect& r, uint8_t instr) {
    if (!validRect(r)) return;
    for (int t = r.t0; t <= r.t1; ++t)
        for (int s = r.s0; s <= r.s1; ++s) {
            Step& st = p.tracks[t].steps[s];
            const uint8_t v = mapInstrument(t, instr);
            if (r.single()) {
                const bool plays = isSampleInstrument(v) || isSynthInstrument(v);
                if (st.note == kNoteEmpty && plays) st.note = 60;
                if (st.note < kNoteEmpty && plays) continue;   // specials keep theirs
                st.instrument = v;
            } else if (st.note != kNoteEmpty) {
                // 2.x: OFF / CUT / FADE steps of the selection take the new
                // instrument too (user request; stock keeps theirs, so 1.9.x
                // does), so a re-instrumented live take stays consistent.
                st.instrument = v;
            }
        }
}

// The value a step gets when its Fx type changes: the default, inside the
// engine range (Bit Depth defaulted to 0 below its 4..16; manual p.176,
// MANUAL_AUDIT_2026-10-23 #9).
static uint8_t newFxValue(uint8_t type) {
    return uint8_t(clampi(fxInfo(type).defaultValue, seq::fxMin(type), seq::fxMax(type)));
}

// An FX cell by its list type and value: a Z is stored as type 0 + 0xD0 + n.
static void setFx(StepFx& f, uint8_t type, uint8_t value) {
    f.type = type == kFxSynthPreset ? 0 : type;
    f.value = type == kFxSynthPreset ? uint8_t(kFxPresetCmdBase + value) : value;
}

void writeFxType(Pattern& p, const SelRect& r, int col, uint8_t type) {
    if (!validRect(r) || col < 2) return;
    const int slot = fxSlotForColumn(col);
    for (int t = r.t0; t <= r.t1; ++t)
        for (int s = r.s0; s <= r.s1; ++s) {
            StepFx& f = p.tracks[t].steps[s].fx[slot];
            if (fxLogicalType(f.type, f.value) != type) setFx(f, type, newFxValue(type));
        }
}

void writeFxValue(Pattern& p, const SelRect& r, int col, uint8_t value) {
    if (!validRect(r) || col < 2) return;
    const int slot = fxSlotForColumn(col);
    for (int t = r.t0; t <= r.t1; ++t)
        for (int s = r.s0; s <= r.s1; ++s) {
            StepFx& f = p.tracks[t].steps[s].fx[slot];
            const uint8_t t = fxLogicalType(f.type, f.value);
            setFx(f, t, uint8_t(clampi(value, seq::fxMin(t), seq::fxMax(t))));
        }
}

int stepNote(Pattern& p, const SelRect& r, int delta, uint8_t curInstr) {
    // spec 06 §1.7 Note column (0x12c40).
    if (!validRect(r)) return -1;
    if (r.single()) {
        Step& s = p.tracks[r.t0].steps[r.s0];
        if (s.note == kNoteEmpty) {
            if (delta > 0) s.note = 60;
            else s.note = int8_t(clampi(-1 + delta, kNoteOff, -1));
            if (isSampleInstrument(s.instrument)) s.instrument = mapInstrument(r.t0, curInstr);
        } else {
            s.note = int8_t(clampi(s.note + delta, kNoteOff, kNoteMax));
        }
        return s.note;
    }
    for (int t = r.t0; t <= r.t1; ++t)
        for (int s = r.s0; s <= r.s1; ++s) {
            Step& st = p.tracks[t].steps[s];
            if (st.note >= 0) st.note = int8_t(clampi(st.note + delta, 0, 127));
        }
    return -1;
}

void stepInstrument(Pattern& p, const SelRect& r, int delta) {
    if (!validRect(r)) return;
    for (int t = r.t0; t <= r.t1; ++t)
        for (int s = r.s0; s <= r.s1; ++s) {
            Step& st = p.tracks[t].steps[s];
            if (!r.single() && st.note < 0) continue;
            const int lo = isMidiTrack(t) ? kFirstMidiInstrument : 0;
            int v = mapInstrument(t, st.instrument) + delta;
            st.instrument = uint8_t(clampi(v, lo, kFirstSynthInstrument + kSynthSlotCount - 1));   // + S1..S3
            if (r.single() && st.note == kNoteEmpty) st.note = 60;
        }
}

void stepFxValue(Pattern& p, const SelRect& r, int col, int delta) {
    if (!validRect(r) || col < 2) return;
    const int slot = fxSlotForColumn(col);
    for (int t = r.t0; t <= r.t1; ++t)
        for (int s = r.s0; s <= r.s1; ++s) {
            StepFx& f = p.tracks[t].steps[s].fx[slot];
            const uint8_t t = fxLogicalType(f.type, f.value);
            if (t == 0 && !r.single()) continue;
            setFx(f, t, uint8_t(clampi(int(fxLogicalValue(f.type, f.value)) + delta, seq::fxMin(t), seq::fxMax(t))));
        }
}

int fxOrderIndex(uint8_t type) {
    for (int i = 0; i < kFxListCount; ++i)
        if (kFxMenuOrder[i] == type) return i;
    return 0;
}

void stepFxType(Pattern& p, const SelRect& r, int col, int delta) {
    if (!validRect(r) || col < 2) return;
    const int slot = fxSlotForColumn(col);
    for (int t = r.t0; t <= r.t1; ++t)
        for (int s = r.s0; s <= r.s1; ++s) {
            StepFx& f = p.tracks[t].steps[s].fx[slot];
            const uint8_t t = fxLogicalType(f.type, f.value);
            int idx = fxOrderIndex(t) + delta;
            // Wraps to "none" past the end (spec 06 §1.7).
            if (idx >= kFxListCount || idx < 0) idx = 0;
            const uint8_t nt = kFxMenuOrder[idx];
            if (nt != t) setFx(f, nt, newFxValue(nt));
        }
}

uint8_t fxValueFromPad(uint8_t type, int pad) {
    // spec 16 §B.7 (0x14458): with n = max - min, a range shorter than the
    // pads gives one value per pad (the rest give max); otherwise
    // round(min + n*p/47). Roll, the LFO rates and Reverse follow from it.
    const int lo = seq::fxMin(type), hi = seq::fxMax(type);
    if (pad < 0) pad = 0;
    if (pad > 47) pad = 47;
    const int n = hi - lo;
    if (n < 47) return uint8_t(lo + (pad < n ? pad : n));
    return uint8_t(std::lround(float(lo) + float(n) * float(pad) / 47.0f));
}

namespace {
constexpr uint8_t kGridsNodes[25][3][32] = {
    {{255,0,0,0,0,0,145,0,0,0,0,0,218,0,0,0,72,0,36,0,182,0,0,0,109,0,0,0,72,0,0,0},
     {36,0,109,0,0,0,8,0,255,0,0,0,0,0,72,0,0,0,182,0,0,0,36,0,218,0,0,0,145,0,0,0},
     {170,0,113,0,255,0,56,0,170,0,141,0,198,0,56,0,170,0,113,0,226,0,28,0,170,0,113,0,198,0,85,0}},
    {{229,0,25,0,102,0,25,0,204,0,25,0,76,0,8,0,255,0,8,0,51,0,25,0,178,0,25,0,153,0,127,0},
     {28,0,198,0,56,0,56,0,226,0,28,0,141,0,28,0,28,0,170,0,28,0,28,0,255,0,113,0,85,0,85,0},
     {159,0,159,0,255,0,63,0,159,0,159,0,191,0,31,0,159,0,127,0,255,0,31,0,159,0,127,0,223,0,95,0}},
    {{255,0,0,0,127,0,0,0,0,0,102,0,0,0,229,0,0,0,178,0,204,0,0,0,76,0,51,0,153,0,25,0},
     {0,0,127,0,0,0,0,0,255,0,191,0,31,0,63,0,0,0,95,0,0,0,0,0,223,0,0,0,31,0,159,0},
     {255,0,85,0,148,0,85,0,127,0,85,0,106,0,63,0,212,0,170,0,191,0,170,0,85,0,42,0,233,0,21,0}},
    {{255,0,212,0,63,0,0,0,106,0,148,0,85,0,127,0,191,0,21,0,233,0,0,0,21,0,170,0,0,0,42,0},
     {0,0,0,0,141,0,113,0,255,0,198,0,0,0,56,0,0,0,85,0,56,0,28,0,226,0,28,0,170,0,56,0},
     {255,0,231,0,255,0,208,0,139,0,92,0,115,0,92,0,185,0,69,0,46,0,46,0,162,0,23,0,208,0,46,0}},
    {{255,0,31,0,63,0,63,0,127,0,95,0,191,0,63,0,223,0,31,0,159,0,63,0,31,0,63,0,95,0,31,0},
     {8,0,0,0,95,0,63,0,255,0,0,0,127,0,0,0,8,0,0,0,159,0,63,0,255,0,223,0,191,0,31,0},
     {76,0,25,0,255,0,127,0,153,0,51,0,204,0,102,0,76,0,51,0,229,0,127,0,153,0,51,0,178,0,102,0}},
    {{255,0,51,0,25,0,76,0,0,0,0,0,102,0,0,0,204,0,229,0,0,0,178,0,0,0,153,0,127,0,8,0},
     {178,0,127,0,153,0,204,0,255,0,0,0,25,0,76,0,102,0,51,0,0,0,0,0,229,0,25,0,25,0,204,0},
     {178,0,102,0,255,0,76,0,127,0,76,0,229,0,76,0,153,0,102,0,255,0,25,0,127,0,51,0,204,0,51,0}},
    {{255,0,0,0,223,0,0,0,31,0,8,0,127,0,0,0,95,0,0,0,159,0,0,0,95,0,63,0,191,0,0,0},
     {51,0,204,0,0,0,102,0,255,0,127,0,8,0,178,0,25,0,229,0,0,0,76,0,204,0,153,0,51,0,25,0},
     {255,0,226,0,255,0,255,0,198,0,28,0,141,0,56,0,170,0,56,0,85,0,28,0,170,0,28,0,113,0,56,0}},
    {{223,0,0,0,63,0,0,0,95,0,0,0,223,0,31,0,255,0,0,0,159,0,0,0,127,0,31,0,191,0,31,0},
     {0,0,0,0,109,0,0,0,218,0,0,0,182,0,72,0,8,0,36,0,145,0,36,0,255,0,8,0,182,0,72,0},
     {255,0,72,0,218,0,36,0,218,0,0,0,145,0,0,0,255,0,36,0,182,0,36,0,182,0,0,0,109,0,0,0}},
    {{255,0,0,0,218,0,0,0,36,0,0,0,218,0,0,0,182,0,109,0,255,0,0,0,0,0,0,0,145,0,72,0},
     {159,0,0,0,31,0,127,0,255,0,31,0,0,0,95,0,8,0,0,0,191,0,31,0,255,0,31,0,223,0,63,0},
     {255,0,31,0,63,0,31,0,95,0,31,0,63,0,127,0,159,0,31,0,63,0,31,0,223,0,223,0,191,0,191,0}},
    {{226,0,28,0,28,0,141,0,8,0,8,0,255,0,8,0,113,0,28,0,198,0,85,0,56,0,198,0,170,0,28,0},
     {8,0,95,0,8,0,8,0,255,0,63,0,31,0,223,0,8,0,31,0,191,0,8,0,255,0,127,0,127,0,159,0},
     {115,0,46,0,255,0,185,0,139,0,23,0,208,0,115,0,231,0,69,0,255,0,162,0,139,0,115,0,231,0,92,0}},
    {{145,0,0,0,0,0,109,0,0,0,0,0,255,0,109,0,72,0,218,0,0,0,0,0,36,0,0,0,182,0,0,0},
     {0,0,127,0,159,0,127,0,159,0,191,0,223,0,63,0,255,0,95,0,31,0,95,0,31,0,8,0,63,0,8,0},
     {255,0,0,0,145,0,0,0,182,0,109,0,109,0,109,0,218,0,0,0,72,0,0,0,182,0,72,0,182,0,36,0}},
    {{255,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,255,0,0,0,218,0,72,36,0,0,182,0,0,0,145,109},
     {0,0,127,0,0,0,42,0,212,0,0,212,0,0,212,0,0,0,0,0,42,0,0,0,255,0,0,0,170,170,127,85},
     {145,0,109,109,218,109,72,0,145,0,72,0,218,0,109,0,182,0,109,0,255,0,72,0,182,109,36,109,255,109,109,0}},
    {{255,0,0,0,255,0,191,0,0,0,0,0,95,0,63,0,31,0,0,0,223,0,223,0,0,0,8,0,159,0,127,0},
     {0,0,85,0,56,0,28,0,255,0,28,0,0,0,226,0,0,0,170,0,56,0,113,0,198,0,0,0,113,0,141,0},
     {255,0,42,0,233,0,63,0,212,0,85,0,191,0,106,0,191,0,21,0,170,0,8,0,170,0,127,0,148,0,148,0}},
    {{255,0,0,0,0,0,63,0,191,0,95,0,31,0,223,0,255,0,63,0,95,0,63,0,159,0,0,0,0,0,127,0},
     {72,0,0,0,0,0,0,0,255,0,0,0,0,0,0,0,72,0,72,0,36,0,8,0,218,0,182,0,145,0,109,0},
     {255,0,162,0,231,0,162,0,231,0,115,0,208,0,139,0,185,0,92,0,185,0,46,0,162,0,69,0,162,0,23,0}},
    {{255,0,0,0,51,0,0,0,0,0,0,0,102,0,0,0,204,0,0,0,153,0,0,0,0,0,0,0,51,0,0,0},
     {0,0,0,0,8,0,36,0,255,0,0,0,182,0,8,0,0,0,0,0,72,0,109,0,145,0,0,0,255,0,218,0},
     {212,0,8,0,170,0,0,0,127,0,0,0,85,0,8,0,255,0,8,0,170,0,0,0,127,0,0,0,42,0,8,0}},
    {{255,0,0,0,0,0,0,0,36,0,0,0,182,0,0,0,218,0,0,0,0,0,0,0,72,0,0,0,145,0,109,0},
     {36,0,36,0,0,0,0,0,255,0,0,0,182,0,0,0,0,0,0,0,0,0,0,109,218,0,0,0,145,0,72,72},
     {255,0,28,0,226,0,56,0,198,0,0,0,0,0,28,28,170,0,0,0,141,0,0,0,113,0,0,0,85,85,85,85}},
    {{255,0,0,0,0,0,95,0,0,0,127,0,0,0,0,0,223,0,95,0,63,0,31,0,191,0,0,0,159,0,0,0},
     {0,0,31,0,255,0,0,0,0,0,95,0,223,0,0,0,0,0,63,0,191,0,0,0,0,0,0,0,159,0,127,0},
     {141,0,28,0,28,0,28,0,113,0,8,0,8,0,8,0,255,0,0,0,226,0,0,0,198,0,56,0,170,0,85,0}},
    {{255,0,0,0,8,0,0,0,182,0,0,0,72,0,0,0,218,0,0,0,36,0,0,0,145,0,0,0,109,0,0,0},
     {0,0,51,25,76,25,25,0,153,0,0,0,127,102,178,0,204,0,0,0,0,0,255,0,0,0,102,0,229,0,76,0},
     {113,0,0,0,141,0,85,0,0,0,0,0,170,0,0,0,56,28,255,0,0,0,0,0,198,0,0,0,226,0,0,0}},
    {{255,0,8,0,28,0,28,0,198,0,56,0,56,0,85,0,255,0,85,0,113,0,113,0,226,0,141,0,170,0,141,0},
     {0,0,0,0,0,0,0,0,255,0,0,0,127,0,0,0,0,0,0,0,0,0,0,0,63,0,0,0,191,0,0,0},
     {255,0,0,0,255,0,127,0,0,0,85,0,0,0,212,0,0,0,212,0,42,0,170,0,0,0,127,0,0,0,0,0}},
    {{255,0,0,0,0,0,218,0,182,0,0,0,0,0,145,0,145,0,36,0,0,0,109,0,109,0,0,0,72,0,36,0},
     {0,0,0,0,109,0,8,0,72,0,0,0,255,0,182,0,0,0,0,0,145,0,8,0,36,0,8,0,218,0,182,0},
     {255,0,0,0,0,0,226,0,85,0,0,0,141,0,0,0,0,0,0,0,170,0,56,0,198,0,0,0,113,0,28,0}},
    {{255,0,0,0,113,0,0,0,198,0,56,0,85,0,28,0,255,0,0,0,226,0,0,0,170,0,0,0,141,0,0,0},
     {0,0,0,0,0,0,0,0,255,0,145,0,109,0,218,0,36,0,182,0,72,0,72,0,255,0,0,0,0,0,109,0},
     {36,0,36,0,145,0,0,0,72,0,72,0,182,0,0,0,72,0,72,0,218,0,0,0,109,0,109,0,255,0,0,0}},
    {{255,0,0,0,218,0,0,0,145,0,0,0,36,0,0,0,218,0,0,0,36,0,0,0,182,0,72,0,0,0,109,0},
     {0,0,0,0,8,0,0,0,255,0,85,0,212,0,42,0,0,0,0,0,8,0,0,0,85,0,170,0,127,0,42,0},
     {109,0,109,0,255,0,0,0,72,0,72,0,218,0,0,0,145,0,182,0,255,0,0,0,36,0,36,0,218,0,8,0}},
    {{255,0,0,0,42,0,0,0,212,0,0,0,8,0,212,0,170,0,0,0,85,0,0,0,212,0,8,0,127,0,8,0},
     {255,0,85,0,0,0,0,0,226,0,85,0,0,0,198,0,0,0,141,0,56,0,0,0,170,0,28,0,0,0,113,0},
     {113,0,56,0,255,0,0,0,85,0,56,0,226,0,0,0,0,0,170,0,0,0,141,0,28,0,28,0,198,0,28,0}},
    {{255,0,0,0,229,0,0,0,204,0,204,0,0,0,76,0,178,0,153,0,51,0,178,0,178,0,127,0,102,51,51,25},
     {0,0,0,0,0,0,0,31,0,0,0,0,255,0,0,31,0,0,8,0,0,0,191,159,127,95,95,0,223,0,63,0},
     {255,0,255,0,204,204,204,204,0,0,51,51,51,51,0,0,204,0,204,0,153,153,153,153,153,0,0,0,102,102,102,102}},
    {{170,0,0,0,0,255,0,0,198,0,0,0,0,28,0,0,141,0,0,0,0,226,0,0,56,0,0,113,0,85,0,0},
     {255,0,0,0,0,113,0,0,85,0,0,0,0,226,0,0,141,0,0,8,0,170,56,56,198,0,0,56,0,141,28,0},
     {255,0,0,0,0,191,0,0,159,0,0,0,0,223,0,0,95,0,0,0,0,63,0,0,127,0,0,0,0,31,0,0}}
};
bool isPrime1Based(int n) {
    if (n < 2) return false; if (n == 2 || n == 3) return true; if ((n & 1) == 0 || (n % 3) == 0) return false;
    for (int i = 5; i * i <= n; i += 6) if (n % i == 0 || n % (i + 2) == 0) return false;
    return true;
}
bool isFib1Based(int n) {
    if (n <= 0) return false; int a = 1, b = 1; while (a < n) { int c = a + b; a = b; b = c; } return a == n;
}
void generateGrids(GenContext& ctx) {
    const int baseCh = ctx.where - 7, nodeIdx = clampi(ctx.param - 1, 0, 24);
    for (int ti = 0; ti < ctx.numTracks; ++ti) {
        const int ch = (ctx.numTracks >= 3) ? ((baseCh + ti) % 3) : baseCh;
        const uint8_t* steps32 = kGridsNodes[nodeIdx][ch];
        for (int row = 0; row < ctx.rows; ++row) {
            const uint8_t w = steps32[row & 31];
            if (w > 0) { ctx.hitMask[row] |= uint16_t(1u << ti); if (w >= 192) ctx.accentMask[row] |= uint16_t(1u << ti); }
        }
    }
}
void generateBernoulli(GenContext& ctx) {
    const int prob = clampi(ctx.param, 1, 99); bool hasSrc = false;
    for (int row = 0; row < ctx.rows; ++row) {
        const Step& src = ctx.pattern.tracks[ctx.rect.t0].steps[ctx.rect.s0 + row];
        if ((ctx.col == 0) ? (src.note >= 0) : (src.note >= 0 || src.fx[0].used() || src.fx[1].used())) { hasSrc = true; break; }
    }
    for (int row = 0; row < ctx.rows; ++row) {
        const Step& src = ctx.pattern.tracks[ctx.rect.t0].steps[ctx.rect.s0 + row];
        const bool pulse = hasSrc ? ((ctx.col == 0) ? (src.note >= 0) : (src.note >= 0 || src.fx[0].used() || src.fx[1].used())) : ((row % 2) == 0);
        if (!pulse) continue;
        if (int(ctx.rnd(ctx.rndCtx) % 100u) < prob) ctx.hitMask[row] |= 1u;
        else if (ctx.numTracks > 1) ctx.hitMask[row] |= uint16_t(1u << (1 + int(ctx.rnd(ctx.rndCtx) % uint32_t(ctx.numTracks - 1))));
    }
}
void generateTuring(GenContext& ctx) {
    const int mut = clampi(ctx.param, 0, 100);
    for (int ti = 0; ti < ctx.numTracks; ++ti) {
        const uint32_t r32 = ctx.rnd(ctx.rndCtx);
        uint16_t reg = uint16_t((r32 ^ (r32 >> 16)) & 0xFFFFu);
        if (__builtin_popcount(unsigned(reg)) < 4) reg ^= 0x5A3Cu;
        for (int row = 0; row < ctx.rows; ++row) {
            const uint16_t outBit = reg & 1u; if (outBit) ctx.hitMask[row] |= uint16_t(1u << ti);
            uint16_t fb = outBit; if (mut > 0 && int(ctx.rnd(ctx.rndCtx) % 100u) < mut) fb ^= 1u;
            reg = uint16_t((reg >> 1) | (fb << 15));
        }
    }
}
void generateShiftRegister(GenContext& ctx) {
    const int offset = clampi(ctx.param, 1, 8); bool hasSrc = false;
    for (int row = 0; row < ctx.rows; ++row) {
        const Step& src = ctx.pattern.tracks[ctx.rect.t0].steps[ctx.rect.s0 + row];
        if ((ctx.col == 0) ? (src.note >= 0) : (src.note >= 0 || src.fx[0].used() || src.fx[1].used())) { hasSrc = true; break; }
    }
    for (int row = 0; row < ctx.rows; ++row) {
        const Step& src = ctx.pattern.tracks[ctx.rect.t0].steps[ctx.rect.s0 + row];
        const bool trig = hasSrc ? ((ctx.col == 0) ? (src.note >= 0) : (src.note >= 0 || src.fx[0].used() || src.fx[1].used())) : ((row % 4) == 0);
        if (!trig) continue;
        if (ctx.numTracks == 1) {
            if (row + offset < ctx.rows) ctx.hitMask[row + offset] |= 1u;
            if (row + 2 * offset < ctx.rows) ctx.hitMask[row + 2 * offset] |= 1u;
        } else {
            for (int ti = 0; ti < ctx.numTracks; ++ti) if (row + ti * offset < ctx.rows) ctx.hitMask[row + ti * offset] |= uint16_t(1u << ti);
        }
    }
}
void generateBounce(GenContext& ctx) {
    const float decay = float(clampi(ctx.param, 10, 95)) * 0.01f;
    float pos = 0.0f, interval = ctx.rows > 4 ? (float(ctx.rows) / 4.0f) : 2.0f; if (interval < 2.0f) interval = 2.0f;
    int bounceIdx = 0, lastStep = -1;
    while (true) {
        int step = int(std::lround(pos)); if (step <= lastStep) step = lastStep + 1; if (step >= ctx.rows) break;
        lastStep = step; ctx.hitMask[step] |= uint16_t(1u << (bounceIdx % ctx.numTracks));
        pos += interval; interval *= decay; if (interval < 1.0f) interval = 1.0f; ++bounceIdx;
    }
}
void generateFibPrime(GenContext& ctx) {
    const bool fib = ctx.where == 14; const int baseOff = clampi(ctx.param, 0, 15);
    for (int ti = 0; ti < ctx.numTracks; ++ti) for (int row = 0; row < ctx.rows; ++row)
        if (fib ? isFib1Based(row + 1 + baseOff + ti) : isPrime1Based(row + 1 + baseOff + ti)) ctx.hitMask[row] |= uint16_t(1u << ti);
}
void generateAutomata(GenContext& ctx) {
    const uint8_t rule = uint8_t(clampi(ctx.param, 0, 255));
    const int w = ctx.numTracks < 8 ? 8 : ctx.numTracks;
    uint16_t state = uint16_t(1u << (ctx.numTracks > 1 ? (ctx.numTracks / 2) : 0));
    const uint16_t mask = (w >= 16) ? 0xFFFFu : uint16_t((1u << w) - 1u);
    for (int row = 0; row < ctx.rows; ++row) {
        ctx.hitMask[row] = uint16_t(state & ((ctx.numTracks >= 16) ? 0xFFFFu : ((1u << ctx.numTracks) - 1u)));
        uint16_t next = 0;
        for (int i = 0; i < w; ++i) {
            const uint8_t nb = uint8_t((((uint32_t(state) >> ((i + w - 1) % w)) & 1u) << 2) |
                                       (((uint32_t(state) >> i) & 1u) << 1) |
                                       ((uint32_t(state) >> ((i + 1) % w)) & 1u));
            if ((rule >> nb) & 1u) next |= uint16_t(1u << i);
        }
        state = next & mask;
    }
}
void generateClockDivider(GenContext& ctx) {
    const int mode = clampi(ctx.param, 1, 3);
    static constexpr uint16_t kBin[8] = {2, 4, 8, 16, 32, 64, 128, 256};
    static constexpr uint8_t kPrime[8] = {2, 3, 5, 7, 11, 13, 17, 19};
    for (int row = 0; row < ctx.rows; ++row) {
        const int rot = (mode == 3) ? ((ctx.numTracks > 1) ? ((row / 4) % ctx.numTracks) : ((row / 4) & 7)) : 0;
        for (int ti = 0; ti < ctx.numTracks; ++ti) {
            const int div = (mode == 2) ? int(kPrime[(ti + rot) & 7]) : int(kBin[(ti + rot) & 7]);
            if (div > 0 && (row % div) == 0) ctx.hitMask[row] |= uint16_t(1u << ti);
        }
    }
}
constexpr FillGenDesc kGenerators[] = {
    {"Grids Ch1", "Map",    1,  25,  1, ParamFmt::Int,     true,  generateGrids},
    {"Grids Ch2", "Map",    1,  25,  1, ParamFmt::Int,     true,  generateGrids},
    {"Grids Ch3", "Map",    1,  25,  1, ParamFmt::Int,     true,  generateGrids},
    {"Bernoulli", "Prob",   1,  99, 70, ParamFmt::Percent, false, generateBernoulli},
    {"Turing",    "Mutate", 0, 100, 15, ParamFmt::Percent, false, generateTuring},
    {"Shift Reg", "Offset", 1,   8,  1, ParamFmt::Int,     false, generateShiftRegister},
    {"Bounce",    "Decay", 10,  95, 70, ParamFmt::Percent, false, generateBounce},
    {"Fibonacci", "Offset", 0,  15,  0, ParamFmt::Int,     false, generateFibPrime},
    {"Prime",     "Offset", 0,  15,  0, ParamFmt::Int,     false, generateFibPrime},
    {"Automata",  "Rule",   0, 255, 30, ParamFmt::Int,     false, generateAutomata},
    {"Clk Div",   "Mode",   1,   3,  1, ParamFmt::ClkMode, false, generateClockDivider},
};
static constexpr int kGenCount = int(sizeof(kGenerators) / sizeof(kGenerators[0]));
static_assert(kStockWhereCount + kGenCount == kFillWhereCount, "kFillWhereCount mismatch");
static_assert(kFillWhereCount <= kMaxFillWhere, "Increase kMaxFillWhere");
}  // namespace

int fillWhereCount() { return kStockWhereCount + kGenCount; }

const FillGenDesc* fillGenDesc(int where) {
    if (where < kStockWhereCount || where >= fillWhereCount()) return nullptr;
    return &kGenerators[where - kStockWhereCount];
}

void formatFillParam(int where, int val, char* buf, int cap) {
    if (!buf || cap <= 0) return;
    const FillGenDesc* d = fillGenDesc(where);
    if (!d) { buf[0] = 0; return; }
    if (d->format == ParamFmt::ClkMode) {
        static const char* kM[3] = {"Bin", "Prime", "Rot"};
        std::snprintf(buf, size_t(cap), "%s", kM[clampi(val - 1, 0, 2)]);
    } else if (d->format == ParamFmt::Percent) {
        std::snprintf(buf, size_t(cap), "%d %%", val);
    } else {
        std::snprintf(buf, size_t(cap), "%d", val);
    }
}

void fill(Pattern& p, const SelRect& r, int col, const FillParams& f, uint8_t rootNote, uint8_t curInstr,
          RandFn rnd, void* rndCtx, IStorage* storage) {
    if (!validRect(r)) return;
    const int L = r.rows(), numTracks = r.t1 - r.t0 + 1;
    auto rand = [&](int lo, int hi) -> int { return hi <= lo ? lo : lo + int(rnd(rndCtx) % uint32_t(hi - lo + 1)); };
    auto snap = [&](int n) -> int { int k = 0; while (k < 12 && !isInScale(n + k, rootNote, uint8_t(f.scaleOrFx))) ++k; return clampi(n + (k < 12 ? k : 0), 0, 127); };
    const FillGenDesc* desc = fillGenDesc(f.where);
    const int param = desc ? clampi(f.param[f.where], desc->paramMin, desc->paramMax)
                           : ((f.where >= 4 && f.where <= 6) ? f.param[f.where] : 1);
    uint16_t hitMask[kStepCount] = {}, accentMask[kStepCount] = {};
    if (desc) {
        GenContext ctx{p, r, col, L, numTracks, f.where, param, rootNote, curInstr, rnd, rndCtx, storage, hitMask, accentMask};
        desc->fn(ctx);
    }
    for (int t = r.t0; t <= r.t1; ++t) {
        const int ti = t - r.t0;
        for (int row = 0; row < L; ++row) {
            Step& st = p.tracks[t].steps[r.s0 + row]; bool sel = false;
            if (desc) {
                sel = ((hitMask[row] >> ti) & 1u) != 0;
            } else {
                switch (f.where) {
                    case 0: sel = st.note >= 0; break; case 1: sel = st.note < 0; break;
                    case 2: sel = st.fx[0].used() || st.fx[1].used(); break; case 3: sel = !st.fx[0].used() && !st.fx[1].used(); break;
                    case 4: sel = int(rnd(rndCtx) % 128) < param; break; case 5: sel = param > 0 && row % param == 0; break;
                    case 6: { const int e = param > 0 ? param : 1; const float sp = float(L) / float(e); sel = std::fabs(std::round(float(row) / sp) * sp - float(row)) <= 0.5f; break; }
                    default: break;
                }
            }
            if (!sel) continue;
            int v = (f.type == 0) ? f.from :
                    (f.type == 1 ?
                        ((desc && desc->customAccent) ? (((accentMask[row] >> ti) & 1u) ? f.to : f.from)
                                                      : (L > 1 ? f.from + (f.to - f.from) * row / (L - 1) : f.from))
                        : rand(f.from < f.to ? f.from : f.to, f.from < f.to ? f.to : f.from));
            if (col == 0) {
                int n = snap(v);
                if (f.type == 2) for (int tries = 0; tries < 100 && !isInScale(n, rootNote, uint8_t(f.scaleOrFx)); ++tries) n = rand(f.from < f.to ? f.from : f.to, f.from < f.to ? f.to : f.from);
                if (st.note < 0) st.instrument = mapInstrument(t, curInstr); st.note = int8_t(clampi(n, 0, 127));
            } else if (col == 1) {
                const uint8_t ins = mapInstrument(t, clampi(v, 0, kInstrumentCount - 1));
                if (st.note < 0 && isSampleInstrument(ins)) st.note = 60; st.instrument = ins;
            } else {
                StepFx& fx = st.fx[fxSlotForColumn(col)];
                uint8_t type = (f.scaleOrFx < 0) ? kFxMenuOrder[rand(2, kFxCount - 2)] : kFxMenuOrder[clampi(f.scaleOrFx, 0, kFxCount - 1)];
                fx.type = type; fx.value = uint8_t(clampi(v, seq::fxMin(type), seq::fxMax(type)));
            }
        }
    }
}
}  // namespace pops
}  // namespace ot
