// MIDI CC / SysEx templates and presets: the App side (load / assign / send /
// recall). Cold, non-audio code, kept out of app.cpp (which holds the audio
// callbacks and is built -O2); this file is built -Os with the rest of src/core/app.
#include <cstdio>
#include <cstring>

#include "app/app.h"
#include "app/midi_cc_template.h"
#include "formats/file_io.h"
#include "sdram_bss.h"
#include "sequencer/seq_sink.h"

namespace ot {

namespace {
// A .ccmap / preset read into scratch; larger files are rejected, not cut.
constexpr uint32_t kCcFileMax = 16384;

struct CcBankState {
    App* owner;
    uint8_t* buffer;
    uint32_t size;
    uint32_t pendingAt;
    uint32_t lastSentAt;
    char name[kCcStemCap];
    uint8_t channel;
    uint8_t format;
    uint8_t pendingLen;
    uint8_t pending[163];
};
OT_SDRAM_BSS CcBankState gBank;

void recordPendingBankEdit(App* app, uint8_t slot, uint8_t value) {
    if (gBank.owner != app || !gBank.pendingLen || slot >= gCcTemplate.slotCount) return;
    const CcSlot& s = gCcTemplate.slots[slot];
    const bool alpha = gBank.pendingLen == 44;
    const int base = alpha ? 7 : 6;
    const int offset = s.rxOffset - base;
    if (s.valid && offset >= 0 && offset < (alpha ? 36 : 145))
        gBank.pending[base + offset] = uint8_t(scaleCcSlotValue(s, value));
}

// Format a Patches/MIDI asset path: "Patches/MIDI/<stem><suffix>".
// Returns the number of bytes written (excluding NUL), or 0 if cap too small.
size_t formatMidiAssetPath(char* out, size_t cap, const char* stem, const char* suffix) {
    if (!out || cap == 0 || !stem || !suffix) return 0;
    int n = std::snprintf(out, cap, "Patches/MIDI/%s%s", stem, suffix);
    return n > 0 && size_t(n) < cap ? size_t(n) : 0;
}

// Build Patches/MIDI/<stem>/<presetName>.ccpre. Returns false if any argument
// is empty, the name holds a path separator, or the path would overflow `cap`.
bool formatPresetPath(char* out, size_t cap, const char* stem, const char* presetName) {
    if (!out || cap == 0 || !stem || !stem[0] || !presetName || !presetName[0]) return false;
    if (std::strpbrk(presetName, "/\\")) return false;
    const int n = std::snprintf(out, cap, "Patches/MIDI/%s/%s.ccpre", stem, presetName);
    return n > 0 && size_t(n) < cap;
}

// formatPresetPath() for a user-entered name: an optional ".ccpre" is dropped.
bool presetPathFromName(char* out, size_t cap, const char* stem, const char* name) {
    char cleanName[24];
    stripSuffixAsciiCI(name, ".ccpre", cleanName, sizeof(cleanName));
    return formatPresetPath(out, cap, stem, cleanName);
}

// Resolve actual filename casing and prefer .ccpre over .syx for the same stem.
bool findPresetFile(IStorage& fs, char* path, size_t cap, bool* isSysex) {
    char* slash = std::strrchr(path, '/');
    if (!slash) return false;
    struct Search {
        char stem[24];
        char file[32];
        bool ccpre;
    } search{};
    stripSuffixAsciiCI(slash + 1, ".ccpre", search.stem, sizeof(search.stem));
    *slash = '\0';
    const auto visit = [](const IStorage::DirEntry& e, void* ctx) -> bool {
        Search& s = *static_cast<Search*>(ctx);
        if (e.isDir || e.name[0] == '.') return true;
        const bool ccpre = endsWithAsciiCI(e.name, ".ccpre");
        if (!ccpre && !endsWithAsciiCI(e.name, ".syx")) return true;
        if (!ccpre && s.ccpre) return true;
        char stem[24];
        const size_t extLen = ccpre ? 6 : 4;
        const size_t nameLen = std::strlen(e.name);
        if (nameLen <= extLen || nameLen - extLen >= sizeof(stem) || nameLen >= sizeof(s.file))
            return true;
        std::memcpy(stem, e.name, nameLen - extLen);
        stem[nameLen - extLen] = '\0';
        if (!eqAsciiCI(stem, s.stem)) return true;
        std::memcpy(s.file, e.name, nameLen + 1);
        s.ccpre = ccpre;
        return true;
    };
    const int32_t result = fs.listDir(path, visit, &search);
    *slash = '/';
    if (result < 0 || !search.file[0]) return false;
    const size_t prefixLen = size_t(slash + 1 - path);
    const size_t fileLen = std::strlen(search.file);
    if (prefixLen + fileLen >= cap) return false;
    std::memcpy(path + prefixLen, search.file, fileLen + 1);
    if (isSysex) *isSysex = !search.ccpre;
    return true;
}
}  // namespace

void configureCcBankCache(App& app, uint8_t* buffer) {
    std::memset(&gBank, 0, sizeof(gBank));
    gBank.owner = &app;
    gBank.buffer = buffer;
}

void App::closeCcBank() {
    if (gBank.owner == this) gBank.size = 0;
}

const char* App::readCcFile(const char* path, uint32_t* got) {
    if (!mem_.scratch || mem_.scratchBytes <= kCcFileMax) return nullptr;
    if (jobBusy()) finishJob();
    *got = 0;
    // A file that fills the whole buffer may have been cut: reject it.
    if (readWholeFile(fs(), path, mem_.scratch, kCcFileMax, got) != FmtStatus::Ok || *got == 0 || *got >= kCcFileMax)
        return nullptr;
    return reinterpret_cast<const char*>(mem_.scratch);
}

// Internal helper: read Patches/MIDI/<stem>.ccmap into scratch and parse it.
// Returns false (and clears gCcTemplate) when the file is missing or malformed.
bool App::loadTemplateFile(const char* stem) {
    invalidateCcRecall();
    closeCcBank();
    char cleanStem[64];
    stripSuffixAsciiCI(stem, ".ccmap", cleanStem, sizeof(cleanStem));

    char path[96];
    if (formatMidiAssetPath(path, sizeof(path), cleanStem, ".ccmap") == 0) {
        clearCcTemplate();
        return false;
    }

    uint32_t got = 0;
    const char* text = readCcFile(path, &got);
    if (!text || !parseCcTemplate(text, got, gCcTemplate)) {
        clearCcTemplate();
        return false;
    }
    return true;
}

bool App::loadCcTemplateForInstrument(const char* name) {
    const int ch = activeMidiChannel();
    if (ch < 0) { clearCcTemplate(); return false; }
    if (!name || !name[0] || std::strcmp(name, "Default") == 0) { clearCcTemplate(); return true; }

    // The per-channel stem is stored as-is; a name that would be cut could not
    // be found again by syncCcTemplateForCurrentInstrument().
    const size_t stemLen = std::strlen(name) - (endsWithAsciiCI(name, ".ccmap") ? 6 : 0);
    if (stemLen == 0 || stemLen >= kCcStemCap) return false;
    char cleanStem[kCcStemCap];
    stripSuffixAsciiCI(name, ".ccmap", cleanStem, sizeof(cleanStem));
    if (!loadTemplateFile(cleanStem)) return false;

    std::snprintf(midiChTemplate_[ch], sizeof(midiChTemplate_[ch]), "%s", cleanStem);
    midiChProgram_[ch] = 0xFF;   // a new synth: program Off until stepped
    gCcTemplate.ownerChannel = uint8_t(ch);   // published last: the sequencer reads it from the audio context
    loadedTemplateCh_ = uint8_t(ch);
    markProjectDirty();
    return true;
}

void App::clearCcTemplate() {
    invalidateCcRecall();
    closeCcBank();
    const int ch = activeMidiChannel();
    if (ch >= 0) {
        midiChTemplate_[ch][0] = '\0';
        midiChProgram_[ch] = 0xFF;
    }
    resetCcTemplate(gCcTemplate);
    loadedTemplateCh_ = ch >= 0 ? uint8_t(ch) : uint8_t(0xFF);
    markProjectDirty();
}

void App::syncCcTemplateForCurrentInstrument() {
    const int ch = activeMidiChannel();
    if (ch < 0) return;
    if (loadedTemplateCh_ == uint8_t(ch)) return;   // fast path: already loaded
    invalidateCcRecall();

    // A failed load has already cleared the assignment (loadTemplateFile()).
    if (midiChTemplate_[ch][0] == '\0') resetCcTemplate(gCcTemplate);
    else if (loadTemplateFile(midiChTemplate_[ch])) gCcTemplate.ownerChannel = uint8_t(ch);   // published last (audio-context reader)
    loadedTemplateCh_ = uint8_t(ch);
}

const char* App::ccTemplateNameForChannel(uint8_t ch) const {
    if (ch >= 16) return "";
    return midiChTemplate_[ch];
}

uint8_t App::midiChProgram(uint8_t ch) const {
    if (ch >= 16) return 0xFF;
    return midiChProgram_[ch];
}

int App::activeMidiChannel() const {
    const uint8_t ci = currentInstrument();
    if (ci < kFirstMidiInstrument) return -1;
    const int ch = int(ci) - int(kFirstMidiInstrument);
    return (ch >= 0 && ch < 16) ? ch : -1;
}

bool App::sendCcSlot(uint8_t slot, uint8_t value) {
    if (!hal_.midi ||
        slot >= kCcTemplateMaxSlots ||
        !gCcTemplate.valid ||
        slot >= gCcTemplate.slotCount) return false;
    const int ch = activeMidiChannel();
    if (ch < 0 || gCcTemplate.ownerChannel != uint8_t(ch)) return false;
    const uint8_t mask = uint8_t(cfg.midiOut & 3);
    syncCcRecallRoute(uint8_t(ch), mask);
    uint8_t tx[48] = {};
    static_assert(sizeof(tx) >= sizeof(CcSlot::msg),
                  "CC slot transaction buffer must fit a complete SysEx slot");
    uint8_t txLen = 0;
    bool overflow = false;
    const bool ok = emitCcSlot(gCcTemplate, slot, uint8_t(ch), value, [&](const uint8_t* data, uint8_t len) {
        if (len > sizeof(tx) - txLen) { overflow = true; return; }
        for (uint8_t i = 0; i < len; ++i) tx[txLen++] = data[i];
    });
    if (ok && !overflow && txLen) {
        recordPendingBankEdit(this, slot, value);
        bool delivered = true;
        if (mask & kMidiPortA)
            delivered = hal_.midi->sendTransaction(MidiPortId::kUsb, tx, txLen) && delivered;
        if (mask & kMidiPortB)
            delivered = hal_.midi->sendTransaction(MidiPortId::kDin, tx, txLen) && delivered;
        if (delivered && mask && value == gCcTemplate.values[slot])
            recall_.known[slot / 8] |= uint8_t(1u << (slot % 8));
        else
            recall_.known[slot / 8] &= uint8_t(~(1u << (slot % 8)));
        return delivered;
    }
    recall_.known[slot / 8] &= uint8_t(~(1u << (slot % 8)));
    return ok && !overflow;
}

bool App::sendCcMacro(uint8_t macroIdx, uint8_t value) {
    if (macroIdx >= kCcTemplateMaxMacros || !gCcTemplate.valid || !gCcTemplate.macros[macroIdx].valid)
        return false;
    const int ch = activeMidiChannel();
    if (ch < 0 || gCcTemplate.ownerChannel != uint8_t(ch)) return false;
    invalidateCcRecall();
    const uint8_t mask = uint8_t(cfg.midiOut & 3);
    uint8_t tx[80] = {};
    uint8_t txLen = 0;
    bool overflow = false;
    const bool ok = emitCcMacro(gCcTemplate, macroIdx, uint8_t(ch), value,
                                [&](const uint8_t* data, uint8_t len) {
        if (len > sizeof(tx) - txLen) { overflow = true; return; }
        for (uint8_t i = 0; i < len; ++i) tx[txLen++] = data[i];
    });
    if (ok && !overflow && txLen && hal_.midi) {
        for (const CcMacroTarget& target : gCcTemplate.macros[macroIdx].targets)
            if (target.slot < gCcTemplate.slotCount)
                recordPendingBankEdit(this, target.slot, gCcTemplate.values[target.slot]);
        bool delivered = true;
        if (mask & kMidiPortA)
            delivered = hal_.midi->sendTransaction(MidiPortId::kUsb, tx, txLen) && delivered;
        if (mask & kMidiPortB)
            delivered = hal_.midi->sendTransaction(MidiPortId::kDin, tx, txLen) && delivered;
        return delivered;
    }
    return ok && !overflow;
}

bool App::stepProgram(int dir) {
    if (!hal_.midi) return false;
    const int ch = activeMidiChannel();
    if (ch < 0 || !gCcTemplate.valid || gCcTemplate.ownerChannel != uint8_t(ch)) return false;
    uint8_t p = midiChProgram_[ch];
    if (p > 127) p = dir < 0 ? 0 : 127;
    p = uint8_t((p + (dir < 0 ? 127 : 1)) & 0x7F);
    midiChProgram_[ch] = p;
    invalidateCcRecall();
    const uint8_t msg[2] = {uint8_t(0xC0 | ch), p};
    routeMidi(*hal_.midi, uint8_t(cfg.midiOut & 3), msg, 2);
    return true;
}

bool App::requestCcDump() {
    if (!hal_.midi || !gCcTemplate.valid || gCcTemplate.ownerChannel >= 16) return false;
    uint8_t msg[24] = {};
    const uint8_t len = buildCcDumpRequest(gCcTemplate, gCcTemplate.ownerChannel, msg, sizeof(msg));
    if (len == 0) return false;
    routeMidiTransaction(*hal_.midi, uint8_t(cfg.midiOut & 3), msg, len);
    return true;
}

// Shared helper: validate preset name, resolve path, and check preconditions.
// Returns true on success with `path` filled in; false otherwise.
bool App::resolveActivePreset(const char* name, char* path, size_t cap) {
    if (!name || !name[0] || !gCcTemplate.valid) return false;
    const int ch = activeMidiChannel();
    if (ch < 0 || gCcTemplate.ownerChannel != uint8_t(ch)) return false;
    const char* stem = midiChTemplate_[ch];
    if (!stem[0]) return false;
    return presetPathFromName(path, cap, stem, name);
}

bool App::saveCcPreset(const char* name, bool preserveBank) {
    char path[128];
    if (!resolveActivePreset(name, path, sizeof(path))) return false;

    if (!mem_.scratch || mem_.scratchBytes <= kCcFileMax) return false;
    if (jobBusy()) finishJob();

    char* buf = reinterpret_cast<char*>(mem_.scratch);
    const int ch = activeMidiChannel();
    const MidiInstrument mi = ch >= 0 ? project.midiInstrument(ch) : MidiInstrument{};
    const size_t n = formatCcPreset(gCcTemplate, ch >= 0 ? midiChTemplate_[ch] : "", mi.cc,
                                    ch >= 0 ? midiChProgram_[ch] : 0xFF, buf, kCcFileMax);
    if (n == 0) return false;

    // mkdir is single-level: Patches, Patches/MIDI, then the template folder.
    IStorage& f = fs();
    if (!f.mkdir("Patches") || !f.mkdir("Patches/MIDI")) return false;
    // Slice path in-place at the last '/' to get the template folder.
    char* slash = std::strrchr(path, '/');
    if (slash) *slash = '\0';
    if (!f.mkdir(path)) return false;
    if (slash) *slash = '/';

    // Write beside the target and rename, so a failed write keeps the old preset.
    char tmpPath[136];
    if (std::snprintf(tmpPath, sizeof(tmpPath), "%s.tmp", path) >= int(sizeof(tmpPath))) {
        return false;
    }
    if (writeWholeFile(f, tmpPath, reinterpret_cast<const uint8_t*>(buf), uint32_t(n)) != FmtStatus::Ok) {
        f.remove(tmpPath);
        return false;
    }
    char bakPath[136];
    if (std::snprintf(bakPath, sizeof(bakPath), "%s.bak", path) >= int(sizeof(bakPath))) {
        f.remove(tmpPath);
        return false;
    }

    if (!f.exists(path)) {
        if (!f.rename(tmpPath, path)) {
            f.remove(tmpPath);
            return false;
        }
        if (f.exists(bakPath)) f.remove(bakPath);
    } else {
        if (f.exists(bakPath) && !f.remove(bakPath)) {
            f.remove(tmpPath);
            return false;
        }
        if (!f.rename(path, bakPath)) {
            f.remove(tmpPath);
            return false;
        }
        if (!f.rename(tmpPath, path)) {
            // A failed restore leaves the backup intact for the next save.
            f.rename(bakPath, path);
            f.remove(tmpPath);
            return false;
        }
        f.remove(bakPath);  // best-effort: the installed target remains authoritative
    }
    if (!preserveBank) closeCcBank();
    markProjectDirty();
    return true;
}

bool App::ccPresetExists(const char* name) {
    char path[128];
    return resolveActivePreset(name, path, sizeof(path)) &&
           findPresetFile(fs(), path, sizeof(path), nullptr);
}

int App::indexCcBankPatches(const char* name, char* names, size_t stride, int maxNames) {
    char path[128];
    bool isSysex = false;
    if (!resolveActivePreset(name, path, sizeof(path)) ||
        !findPresetFile(fs(), path, sizeof(path), &isSysex) || !isSysex) return 0;
    uint32_t size = 0;
    const char* data = readCcFile(path, &size);
    const int count = data ? indexCcSysExBank(gCcTemplate, reinterpret_cast<const uint8_t*>(data), size,
                                               names, stride, maxNames) : 0;
    if (names && gBank.owner == this) {
        gBank.size = 0;
        if (count && gBank.buffer &&
            std::strlen(name) < sizeof(gBank.name)) {
            const size_t compactSize = compactCcSysExBank(gCcTemplate,
                reinterpret_cast<const uint8_t*>(data), size, gBank.buffer, kCcBankCacheBytes);
            if (!compactSize) return count;
            std::memcpy(gBank.name, name, std::strlen(name) + 1);
            gBank.channel = uint8_t(activeMidiChannel());
            gBank.format = gCcTemplate.flags.bankFormat;
            gBank.size = uint32_t(compactSize);
        }
    }
    return count;
}

bool App::loadCcBankPatch(const char* name, int patch, bool forceRefresh) {
    uint8_t previousValues[kCcTemplateMaxSlots];
    std::memcpy(previousValues, gCcTemplate.values, sizeof(previousValues));
    char path[128];
    if (!resolveActivePreset(name, path, sizeof(path))) return false;
    uint32_t size = 0;
    const char* data = nullptr;
    if (gBank.owner == this && gBank.size && gBank.channel == activeMidiChannel() &&
        gBank.format == gCcTemplate.flags.bankFormat && eqAsciiCI(name, gBank.name)) {
        data = reinterpret_cast<const char*>(gBank.buffer);
        size = gBank.size;
    } else {
        bool isSysex = false;
        if (!findPresetFile(fs(), path, sizeof(path), &isSysex) || !isSysex) return false;
        data = readCcFile(path, &size);
    }
    if (!data || !applyCcSysExBankPatch(gCcTemplate, reinterpret_cast<const uint8_t*>(data), size, patch))
        return false;
    markProjectDirty();
    if (ui.active() == kModInstrument) ui.dirty();
    startCcRecall(uint8_t(activeMidiChannel()), 0, forceRefresh ? nullptr : previousValues);
    recall_.ch |= 0x80;
    if (gBank.owner == this && !seq.isPlaying() && !seq.isArmed() && !seq.isCountingIn()) {
        gBank.pendingLen = buildCcBankBulkMessage(gCcTemplate, reinterpret_cast<const uint8_t*>(data),
                                                  size, patch, uint8_t(activeMidiChannel()),
                                                  gBank.pending, sizeof(gBank.pending));
        gBank.pendingAt = millis();
    }
    return true;
}

bool App::loadCcInitDefaults() {
    const int ch = activeMidiChannel();
    if (ch < 0 || !gCcTemplate.valid || gCcTemplate.ownerChannel != uint8_t(ch)) return false;
    // [I] INIT without a preset file uses the template's default values.
    for (int i = 0; i < kCcTemplateMaxSlots; ++i)
        if (gCcTemplate.slots[i].valid)
            gCcTemplate.values[i] = gCcTemplate.slots[i].defaultVal;
    for (int m = 0; m < kCcTemplateMaxMacros; ++m)
        if (gCcTemplate.macros[m].valid)
            gCcTemplate.macroValues[m] = gCcTemplate.macros[m].bipolar ? 64 : gCcTemplate.macros[m].defaultVal;
    markProjectDirty();
    if (ui.active() == kModInstrument) ui.dirty();
    startCcRecall(uint8_t(ch), 0);
    return true;
}

bool App::loadCcPreset(const char* name, bool forceRefresh) {
    char path[128];
    if (!resolveActivePreset(name, path, sizeof(path))) return false;
    bool isSysex = false;
    if (!findPresetFile(fs(), path, sizeof(path), &isSysex)) return false;

    const int ch = activeMidiChannel();
    const char* stem = midiChTemplate_[ch];
    uint8_t previousValues[kCcTemplateMaxSlots];
    std::memcpy(previousValues, gCcTemplate.values, sizeof(previousValues));

    uint32_t got = 0;
    const char* text = readCcFile(path, &got);
    if (!text) return false;
    if (isSysex) {
        // [I] Import matching packets, then recall the template on this channel.
        const auto* bytes = reinterpret_cast<const uint8_t*>(text);
        bool anyMatched = false;
        for (uint32_t i = 0; i < got;) {
            if (bytes[i] != 0xF0) { ++i; continue; }
            uint32_t end = i + 1;
            while (end < got && !(bytes[end] & 0x80)) ++end;
            if (end < got && bytes[end] == 0xF7) {
                bool matched = false;
                applyCcSysExRx(gCcTemplate, bytes + i, size_t(end - i + 1), &matched, true);
                anyMatched |= matched;
                i = end + 1;
            } else {
                ++i;
            }
        }
        if (!anyMatched) return false;
        markProjectDirty();
        if (ui.active() == kModInstrument) ui.dirty();
        startCcRecall(uint8_t(ch), 0, forceRefresh ? nullptr : previousValues);
        return true;
    }

    CcPreset parsed;
    if (!parseCcPreset(text, got, parsed)) return false;

    // A preset belongs to the template it was saved for.
    if (!eqAsciiCI(parsed.name, stem)) return false;

    for (int i = 0; i < kCcTemplateMaxSlots; ++i) {
        if (parsed.has(i) && gCcTemplate.slots[i].valid)
            gCcTemplate.values[i] = parsed.values[i];
    }
    for (int m = 0; m < kCcTemplateMaxMacros; ++m) {
        if (parsed.macroDefMask & uint8_t(1u << m)) {
            CcMacro restored = parsed.macroDefs[m];
            restored.defaultVal = gCcTemplate.macros[m].defaultVal;
            CcMacroTarget targets[kCcMacroMaxTargets];
            std::memcpy(targets, restored.targets, sizeof(targets));
            for (CcMacroTarget& target : restored.targets) target = CcMacroTarget{};
            restored.valid = true;
            if (!restored.label[0]) {
                std::snprintf(restored.label, sizeof(restored.label), "Macro %d", m + 1);
            }
            for (const CcMacroTarget& target : targets) {
                if (target.slot < gCcTemplate.slotCount && gCcTemplate.slots[target.slot].valid)
                    setCcMacroTarget(restored, ccMacroTargetCount(restored), target.slot, target.amount);
            }
            gCcTemplate.macros[m] = restored;
            gCcTemplate.macroConfigMask |= uint8_t(1u << m);
        }
        if ((parsed.macroMask & uint8_t(1u << m)) && gCcTemplate.macros[m].valid)
            gCcTemplate.macroValues[m] = parsed.macroValues[m];
        else if (parsed.macroDefMask & uint8_t(1u << m))
            gCcTemplate.macroValues[m] = gCcTemplate.macros[m].bipolar ? 64 : gCcTemplate.macros[m].defaultVal;
    }

    // Apply cc_a..cc_f and program when the file carries them (legacy files
    // without those keys leave the instrument's state untouched).
    if (ch >= 0 && parsed.ccFieldMask != 0) {
        MidiInstrument mi = project.midiInstrument(ch);
        bool dirty = false;
        for (int i = 0; i < 6; ++i) {
            if (!(parsed.ccFieldMask & uint8_t(1u << i))) continue;
            const uint8_t s = parsed.ccField[i];
            if (s == 0xFF || s == kTemplateProgramSlot ||
                (isTemplateMacroSlot(s) && gCcTemplate.macros[s - kTemplateMacroBase].valid) ||
                (s < kCcTemplateMaxSlots && gCcTemplate.slots[s].valid)) {
                if (mi.cc[i] != s) { mi.cc[i] = s; dirty = true; }
            }
        }
        if ((parsed.ccFieldMask & uint8_t(1u << 6)) && parsed.program != 0xFF &&
            midiChProgram_[ch] != parsed.program) {
            midiChProgram_[ch] = parsed.program;
            dirty = true;
        }
        if (dirty) {
            project.setMidiInstrument(ch, mi);
            markProjectDirty();
        }
    }
    markProjectDirty();

    const bool sendProgram = (parsed.ccFieldMask & uint8_t(1u << 6)) &&
                             parsed.program <= 127 && hal_.midi;
    if (sendProgram) {
        invalidateCcRecall();
        const uint8_t msg[2] = {uint8_t(0xC0 | ch), parsed.program};
        routeMidi(*hal_.midi, uint8_t(cfg.midiOut & 3), msg, sizeof(msg));
    }
    startCcRecall(uint8_t(ch), sendProgram ? 2 : 0,
                  forceRefresh || sendProgram ? nullptr : previousValues);
    return true;
}

void App::invalidateCcRecall() {
    std::memset(recall_.known, 0, sizeof(recall_.known));
}

void App::syncCcRecallRoute(uint8_t ch, uint8_t ports) {
    if (recall_.knownChannel != ch || recall_.knownPorts != ports) {
        invalidateCcRecall();
        recall_.knownChannel = ch;
        recall_.knownPorts = ports;
    }
}

void App::startCcRecall(uint8_t ch, uint8_t initialDelay, const uint8_t* previousValues) {
    if (gBank.owner == this) gBank.pendingLen = 0;
    if (consumeCcTemplateUiDirty()) {
        invalidateCcRecall();
        if (ui.active() == kModInstrument) ui.dirty();
    }
    syncCcRecallRoute(ch, uint8_t(cfg.midiOut & 3));
    if (!hal_.midi) invalidateCcRecall();
    if (recall_.active) previousValues = nullptr;
    std::memset(recall_.changed, 0, sizeof(recall_.changed));
    for (int i = 0; i < kCcTemplateMaxSlots; ++i)
        if (!previousValues || !(recall_.known[i / 8] & (1u << (i % 8))) ||
            previousValues[i] != gCcTemplate.values[i])
            recall_.changed[i / 8] |= uint8_t(1u << (i % 8));
    recall_.active = true;
    recall_.ch = ch;
    recall_.nextSlot = 0;
    // The delay counts App::loop() passes, not a guaranteed wall-clock time.
    recall_.waitTicks = initialDelay;
}

void App::tickCcRecall() {
    if (consumeCcTemplateUiDirty()) {
        invalidateCcRecall();
        if (ui.active() == kModInstrument) ui.dirty();
    }
    if (!recall_.active) return;
    if (activeMidiChannel() != int(recall_.ch & 15) || !hasCcTemplate()) {
        recall_.active = false;
        if (gBank.owner == this) gBank.pendingLen = 0;
        return;
    }
    if (gBank.owner == this && gBank.pendingLen) {
        if (seq.isPlaying() || seq.isArmed() || seq.isCountingIn()) {
            gBank.pendingLen = 0;
        } else {
            const uint32_t now = millis();
            if (now - gBank.pendingAt < 60 || now - gBank.lastSentAt < 60) return;
            const bool alpha = gBank.pendingLen == 44;
            const int base = alpha ? 7 : 6;
            const int count = alpha ? 36 : 145;
            for (int i = 0; i < gCcTemplate.slotCount; ++i) {
                const CcSlot& slot = gCcTemplate.slots[i];
                const int offset = slot.rxOffset - base;
                if (slot.valid && offset >= 0 && offset < count &&
                    scaleCcSlotValue(slot, gCcTemplate.values[i]) != gBank.pending[base + offset]) {
                    gBank.pendingLen = 0;
                    recall_.active = false;
                    ui.notify("MIDI recall interrupted");
                    return;
                }
            }
            if (!alpha) {
                unsigned sum = 0;
                for (int i = 6; i < 161; ++i) sum += gBank.pending[i];
                gBank.pending[161] = uint8_t((0u - sum) & 127);
            }
            const uint8_t mask = uint8_t(cfg.midiOut & 3);
            bool ok = !mask || hal_.midi;
            if (hal_.midi && (mask & kMidiPortA))
                ok = hal_.midi->sendTransaction(MidiPortId::kUsb, gBank.pending, gBank.pendingLen) && ok;
            if (hal_.midi && (mask & kMidiPortB))
                ok = hal_.midi->sendTransaction(MidiPortId::kDin, gBank.pending, gBank.pendingLen) && ok;
            if (!ok) ui.notify("MIDI recall failed");
            if (ok && mask) {
                syncCcRecallRoute(uint8_t(recall_.ch & 15), mask);
                for (int i = 0; i < gCcTemplate.slotCount; ++i) {
                    const CcSlot& slot = gCcTemplate.slots[i];
                    const int offset = slot.rxOffset - base;
                    if (slot.valid && offset >= 0 && offset < count)
                        recall_.known[i / 8] |= uint8_t(1u << (i % 8));
                }
            } else {
                invalidateCcRecall();
            }
            gBank.pendingLen = 0;
            gBank.lastSentAt = now;
            recall_.active = false;
            return;
        }
    }
    if (recall_.waitTicks > 0) {
        --recall_.waitTicks;
        return;
    }

    // Parameter sweep: transmit up to 2 valid slots per tick.
    int sent = 0;
    while (recall_.nextSlot < kCcTemplateMaxSlots && sent < 2) {
        const uint8_t s = recall_.nextSlot++;
        const CcSlot& slot = gCcTemplate.slots[s];
        if (!slot.valid) continue;
        if (slot.flags & 0x01) continue;   // skip_recall
        if (!(recall_.changed[s / 8] & (1u << (s % 8)))) continue;
        if (recall_.ch & 0x80) {
            const bool alpha = gCcTemplate.flags.bankFormat == uint8_t(CcBankFormat::AlphaJunoBld);
            const int offset = slot.rxOffset - (alpha ? 7 : 6);
            if (offset < 0 || offset >= (alpha ? 36 : 145)) continue;
        }
        // One SysEx slot per tick, up to 2 native CC slots; NRPN slots cost
        // 3 packets (7-bit) or 4 packets (14-bit) toward the burst budget.
        int cost = 1;
        if (slot.mode == CcSlotMode::Nrpn || slot.mode == CcSlotMode::Rpn)
            cost = slot.nrpn14Bit ? 4 : 3;
        else if (slot.mode != CcSlotMode::Cc) cost = 2;
        sent += cost;
        if (!sendCcSlot(s, gCcTemplate.values[s])) ui.notify("MIDI recall failed");
    }

    if (recall_.nextSlot >= kCcTemplateMaxSlots)
        recall_.active = false;
    else
        recall_.waitTicks = 1;   // ~5-10 ms gap
}

void App::midiPanic() {
    recall_.active = false;
    invalidateCcRecall();
    if (gBank.owner == this) gBank.pendingLen = 0;
    if (!hal_.midi) return;
    const uint8_t mask = uint8_t(cfg.midiOut & 3);
    for (uint8_t ch = 0; ch < 16; ++ch) {
        const uint8_t st = uint8_t(0xB0u | ch);
        const uint8_t msg[9] = {st, 120, 0, st, 121, 0, st, 123, 0};
        routeMidiTransaction(*hal_.midi, mask, msg, sizeof(msg));
    }
}

}  // namespace ot
