#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC optimize("Os")
#endif

#include "app/midi_cc_template.h"

#include <atomic>
#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <new>

#include "formats/bytes.h"
#include "sdram_bss.h"

namespace ot {

namespace {

constexpr int kMaxLine = 320;
constexpr int kMaxTok = 8;
constexpr size_t kMaxMsg = sizeof(CcSlot::msg);
constexpr uint8_t kNone = 0xFF;

// Publish/unpublish barrier for audio-context readers (Sequencer::sendCcFx).
void fence() { std::atomic_signal_fence(std::memory_order_seq_cst); }

char* ltrim(char* s) {
    while (*s == ' ' || *s == '\t') ++s;
    return s;
}

void rtrim(char* s) {
    char* e = s + std::strlen(s);
    while (e > s && (e[-1] == ' ' || e[-1] == '\t')) --e;
    *e = 0;
}

// Next logical INI line: copied into `line` (truncated to cap - 1), comment
// stripped, trimmed. nullptr at end of text; blank lines come back as "".
char* nextLine(const char*& p, const char* end, char* line, size_t cap) {
    if (p >= end) return nullptr;
    const char* nl = p;
    while (nl < end && *nl != '\n' && *nl != '\r') ++nl;
    size_t n = size_t(nl - p);
    if (n >= cap) n = cap - 1;
    std::memcpy(line, p, n);
    line[n] = 0;
    p = nl;
    while (p < end && (*p == '\n' || *p == '\r')) ++p;

    char* s = ltrim(line);
    if (char* c = std::strchr(s, ';')) *c = 0;
    rtrim(s);
    return s;
}

// "[name]" -> name, or nullptr when the line is not a closed section header.
char* sectionName(char* s) {
    char* close = std::strchr(s, ']');
    if (*s != '[' || !close) return nullptr;
    *close = 0;
    char* name = ltrim(s + 1);
    rtrim(name);
    return name;
}

// "key = value" -> key, val (trimmed); false when there is no '=' or no key.
bool splitKeyValue(char* s, char** key, char** val) {
    char* eq = std::strchr(s, '=');
    if (!eq) return false;
    *eq = 0;
    *key = ltrim(s);
    rtrim(*key);
    *val = ltrim(eq + 1);
    return **key != 0;
}

// strtol(s, end, 10) without libc's locale-aware strtol; saturates far above any field range.
long parseDecimal(const char* s, const char** end) {
    while (*s == ' ' || *s == '\t') ++s;
    const bool neg = *s == '-';
    if (*s == '-' || *s == '+') ++s;
    long v = 0;
    for (; *s >= '0' && *s <= '9'; ++s)
        if (v < 100000) v = v * 10 + (*s - '0');
    if (end) *end = s;
    return neg ? -v : v;
}

int parseInt(const char* s, int lo, int hi) {
    const long v = parseDecimal(s, nullptr);
    return int(v < lo ? lo : (v > hi ? hi : v));
}

// Position of `name` in a NUL-separated list ending in an empty string
// ("a\0b\0" -> a = 0, b = 1); -1 when absent. Each list is in enum order.
int nameIndex(const char* list, const char* name) {
    for (int i = 0; *list; ++i) {
        if (eqAsciiCI(list, name)) return i;
        list += std::strlen(list) + 1;
    }
    return -1;
}

// The first enumerator (Cc / k7Bit / kNone) is the fallback and has no name.
constexpr char kModes[] = "sysex\0nrpn\0rpn\0";
constexpr char kChecksums[] = "roland\0yamaha\0waldorf\0xor\0";
constexpr char kEncodings[] = "7bit\0" "14bit\0" "nib_lo_hi\0" "nib_hi_lo\0";
constexpr char kControlTypes[] = "range\0toggle\0enum\0";

// Parse a two-char hex token like "F0", "3a". Returns false if not hex.
bool parseHexByte(const char* tok, uint8_t* out) {
    if (std::strlen(tok) != 2) return false;
    unsigned int v = 0;
    for (size_t i = 0; i < 2; ++i) {
        const char c = tok[i];
        int d;
        if (c >= '0' && c <= '9') d = c - '0';
        else if (c >= 'A' && c <= 'F') d = c - 'A' + 10;
        else if (c >= 'a' && c <= 'f') d = c - 'a' + 10;
        else return false;
        v = (v << 4) | unsigned(d);
    }
    *out = uint8_t(v);
    return true;
}

// Parse literal bytes and ch/id/cs/vv placeholders into a bounded SysEx
// pattern. Every token is one wire byte, so recorded indices address `out`.
bool parseSysExPattern(const char* val, uint8_t* out, size_t cap, uint8_t* outLen,
                       uint8_t* chIdx, uint8_t* idIdx, uint8_t* vvIdx,
                       uint8_t* vvIdx2, uint8_t* csIdx, bool tolerateUnknown = false) {
    if (!val || !out || !outLen || cap > 0xFF) return false;
    std::memset(out, 0, cap);
    *outLen = 0;
    if (chIdx) *chIdx = kNone;
    if (idIdx) *idIdx = kNone;
    if (vvIdx) *vvIdx = kNone;
    if (vvIdx2) *vvIdx2 = kNone;
    if (csIdx) *csIdx = kNone;
    size_t msgLen = 0;
    const char* p = val;
    while (*p) {
        while (*p == ' ' || *p == '\t') ++p;
        if (*p == 0) break;

        const char* tokStart = p;
        while (*p && *p != ' ' && *p != '\t') ++p;
        size_t tokLen = size_t(p - tokStart);

        char tok[kMaxTok];
        if (tokLen >= sizeof(tok)) {
            if (!tolerateUnknown) return false;
            tokLen = sizeof(tok) - 1;
        }
        std::memcpy(tok, tokStart, tokLen);
        tok[tokLen] = 0;

        uint8_t b = 0;
        switch (nameIndex("ch\0id\0cs\0vv\0", tok)) {
            case 0:
                if (!chIdx || *chIdx != kNone) return false;
                *chIdx = uint8_t(msgLen);
                break;
            case 1:
                if (!idIdx || *idIdx != kNone) return false;
                *idIdx = uint8_t(msgLen);
                break;
            case 2:
                if (!csIdx || *csIdx != kNone) return false;
                *csIdx = uint8_t(msgLen);
                break;
            case 3:
                if (!vvIdx) return false;
                if (*vvIdx == kNone) *vvIdx = uint8_t(msgLen);
                else if (vvIdx2 && *vvIdx2 == kNone) *vvIdx2 = uint8_t(msgLen);
                else if (tolerateUnknown) continue;
                else return false;
                break;
            default:
                if (!parseHexByte(tok, &b)) {
                    if (tolerateUnknown) continue;
                    return false;
                }
                break;
        }
        if (msgLen >= cap) return false;
        out[msgLen++] = b;
    }

    *outLen = uint8_t(msgLen);
    return true;
}

// Intern a group= string into the template's group table, returning its
// dense tile index (0 .. groupCount-1). First-seen casing is preserved.
// Overflow (> 15 unique tags) folds into the last tile so no slot is lost.
uint8_t internGroupName(CcTemplate& tmpl, const char* raw) {
    if (!raw || raw[0] == '\0') return kCcGroupUnset;

    // Truncate first so names that only differ past the visible width dedupe.
    char name[kCcGroupNameCap];
    size_t n = 0;
    while (raw[n] != '\0' && n + 1 < kCcGroupNameCap) {
        name[n] = raw[n];
        ++n;
    }
    name[n] = '\0';

    for (uint8_t i = 0; i < tmpl.groupCount; ++i) {
        if (eqAsciiCI(tmpl.groupNames[i], name)) return i;
    }
    if (tmpl.groupCount < kCcTemplateMaxGroups) {
        const uint8_t idx = tmpl.groupCount++;
        std::memcpy(tmpl.groupNames[idx], name, n + 1);
        return idx;
    }
    return uint8_t(kCcTemplateMaxGroups - 1);
}

// Roland checksum over msg[start..end], skipping the checksum byte itself.
enum SynthKey : uint8_t {
    kSynthName, kSynthChannelBase, kSynthDeviceId, kSynthDumpReq, kSynthDumpChecksum,
    kSynthDumpHeader, kSynthDumpLen, kSynthAutoDump, kSynthBankFormat,
};
constexpr char kSynthKeys[] =
    "name\0channel_base\0device_id\0dump_req\0dump_checksum\0dump_header\0dump_len\0auto_dump\0bank_format\0";
// Keys with a special parser first, then the keys that are plain clamped
// integers (kSlotInts, same order).
constexpr char kSlotKeys[] =
    "label\0group\0type\0options\0options_more\0mode\0checksum\0encoding\0msg\0skip_recall\0signed\0options_from\0"
    "rx_msg\0rx_encoding\0cc\0min\0max\0cs_start\0cs_end\0default\0nrpn_msb\0nrpn_lsb\0nrpn_14bit\0channel\0rx_offset\0";

enum SlotKey : uint8_t {
    kSlotLabel, kSlotGroup, kSlotType, kSlotOptions, kSlotOptionsMore, kSlotMode, kSlotChecksum, kSlotEncoding,
    kSlotMsg, kSlotSkipRecall, kSlotSigned, kSlotOptionsFrom, kSlotRxMsg, kSlotRxEncoding, kSlotFirstInt,
};

struct IntField {
    uint8_t offset;   // byte offset in CcSlot
    int16_t lo, hi;
    bool is16 = false;  // write two bytes (little-endian) when true
};
constexpr IntField kSlotInts[] = {
    {uint8_t(offsetof(CcSlot, cc)), 0, 127},
    {uint8_t(offsetof(CcSlot, min)), 0, 16383, true},
    {uint8_t(offsetof(CcSlot, max)), 0, 16383, true},
    {uint8_t(offsetof(CcSlot, csStart)), -128, 127},
    {uint8_t(offsetof(CcSlot, csEnd)), -128, 127},
    {uint8_t(offsetof(CcSlot, defaultVal)), 0, 127},
    {uint8_t(offsetof(CcSlot, nrpnMsb)), 0, 127},
    {uint8_t(offsetof(CcSlot, nrpnLsb)), 0, 127},
    {uint8_t(offsetof(CcSlot, nrpn14Bit)), 0, 1},
    {uint8_t(offsetof(CcSlot, channel)), 0, 16},
    {uint8_t(offsetof(CcSlot, rxOffset)), -1, 4096, true},
};

void setBit(uint8_t& flags, uint8_t bit, bool on) {
    flags = on ? uint8_t(flags | bit) : uint8_t(flags & ~bit);
}

void applySynthKey(CcTemplate& out, const char* key, const char* val) {
    switch (nameIndex(kSynthKeys, key)) {
        case kSynthName: copyStr(out.name, sizeof(out.name), val); break;
        case kSynthChannelBase: out.channelBase = uint8_t(parseInt(val, 0, 127) & 1); break;
        case kSynthDeviceId: out.deviceId = int8_t(parseInt(val, -1, 127)); break;
        case kSynthDumpReq:
            if (!parseSysExPattern(val, out.dumpReq, sizeof(out.dumpReq), &out.dumpReqLen,
                                   &out.dumpReqChIndex, &out.dumpReqIdIndex, nullptr, nullptr,
                                   &out.dumpReqCsIndex) ||
                out.dumpReqLen < 2 || out.dumpReq[0] != 0xF0 ||
                out.dumpReq[out.dumpReqLen - 1] != 0xF7)
                out.dumpReqLen = 0;
            break;
        case kSynthDumpChecksum:
            out.dumpReqChecksum = CcChecksum(nameIndex(kChecksums, val) + 1);
            break;
        case kSynthDumpHeader: {
            uint8_t ch = kNone, id = kNone, vv = kNone, vv2 = kNone, cs = kNone;
            parseSysExPattern(val, out.dumpHeader, sizeof(out.dumpHeader), &out.dumpHeaderLen,
                              &ch, &id, &vv, &vv2, &cs);
            if (out.dumpHeaderLen == 0 || out.dumpHeader[0] != 0xF0 ||
                ch != kNone || id != kNone || vv != kNone || vv2 != kNone || cs != kNone)
                out.dumpHeaderLen = 0;
            break;
        }
        case kSynthDumpLen: out.dumpLen = uint16_t(parseInt(val, 0, 65535)); break;
        case kSynthAutoDump: out.flags.autoDumpOnPc = parseInt(val, 0, 1) != 0; break;
        case kSynthBankFormat:
            out.flags.bankFormat = uint8_t(eqAsciiCI(val, "alpha_juno_bld") ? CcBankFormat::AlphaJunoBld :
                                           eqAsciiCI(val, "dx7_vmem") ? CcBankFormat::Dx7Vmem : CcBankFormat::None);
            break;
        default: break;
    }
}

bool applySlotKey(CcTemplate& out, CcSlot& s, const char* key, const char* val) {
    const int k = nameIndex(kSlotKeys, key);
    if (k >= kSlotFirstInt) {
        const IntField& f = kSlotInts[k - kSlotFirstInt];
        const int32_t v = parseInt(val, f.lo, f.hi);
        if (f.is16) {
            const uint16_t u = uint16_t(v);
            reinterpret_cast<uint8_t*>(&s)[f.offset] = uint8_t(u & 0xFF);
            reinterpret_cast<uint8_t*>(&s)[f.offset + 1] = uint8_t(u >> 8);
        } else {
            reinterpret_cast<uint8_t*>(&s)[f.offset] = uint8_t(v);
        }
        return true;
    }
    switch (k) {
        case kSlotLabel: copyStr(s.label, sizeof(s.label), val); break;
        case kSlotGroup: s.group = internGroupName(out, val); break;
        case kSlotType: {
            const int type = nameIndex(kControlTypes, val);
            s.type = type < 0 ? uint8_t(CcControlType::kUnset) : uint8_t(type);
            break;
        }
        case kSlotOptions:
        case kSlotOptionsMore: {
            const bool more = (k == kSlotOptionsMore);
            if (more && s.optionsOffset == 0xFFFF) break;
            const size_t cap = sizeof(out.optionPool);
            if (!more) {
                for (size_t p = 0; p < out.optionPoolUsed; ) {
                    const size_t slen = std::strlen(out.optionPool + p);
                    if (std::strcmp(out.optionPool + p, val) == 0) {
                        s.optionsOffset = uint16_t(p);
                        s.optionCount = 1;
                        for (size_t i = 0; i < slen && s.optionCount < kCcSlotMaxOptions; ++i)
                            if (out.optionPool[p + i] == 124) ++s.optionCount;
                        return true;
                    }
                    p += slen + 1;
                }
            }
            const size_t off = more ? s.optionsOffset : out.optionPoolUsed;
            if (off + 2 >= cap) break;
            size_t pos = off;
            if (more) {
                while (pos < cap && out.optionPool[pos]) ++pos;
                if (pos > off && out.optionPool[pos - 1] != 124 && pos + 1 < cap)
                    out.optionPool[pos++] = 124;
            }
            const size_t end = appendStr(out.optionPool, cap, pos, val);
            if (end > pos) {
                s.optionsOffset = uint16_t(off);
                s.optionCount = 1;
                for (size_t i = off; i < end && s.optionCount < kCcSlotMaxOptions; ++i)
                    if (out.optionPool[i] == 124) ++s.optionCount;
                out.optionPoolUsed = uint16_t(end + 1 <= cap ? end + 1 : cap);
            }
            break;
        }
        case kSlotMode: s.mode = CcSlotMode(nameIndex(kModes, val) + 1); break;
        case kSlotChecksum: s.checksum = CcChecksum(nameIndex(kChecksums, val) + 1); break;
        case kSlotEncoding: s.encoding = CcEncoding(nameIndex(kEncodings, val)); break;
        case kSlotMsg:
            parseSysExPattern(val, s.msg, sizeof(s.msg), &s.msgLen, &s.chIndex, &s.idIndex,
                              &s.vvIndex, &s.vvIndex2, &s.csIndex, true);
            break;
        case kSlotRxMsg: {
            uint8_t pattern[20] = {};
            uint8_t patternLen = 0, ch = kNone, id = kNone, cs = kNone, vv = kNone, vv2 = kNone;
            if (!parseSysExPattern(val, pattern, sizeof(pattern), &patternLen, &ch, &id, &vv,
                                   &vv2, &cs) ||
                patternLen < 2 || pattern[0] != 0xF0 || pattern[patternLen - 1] != 0xF7)
                return false;
            size_t offset = out.rxMsgPoolUsed;
            if (s.rxMsgOffset != 0xFFFF &&
                size_t(s.rxMsgOffset) + s.rxMsgLen == out.rxMsgPoolUsed) {
                offset = s.rxMsgOffset;
                out.rxMsgPoolUsed = uint16_t(offset);
            }
            if (offset + patternLen > sizeof(out.rxMsgPool)) {
                return false;
            }
            std::memcpy(out.rxMsgPool + offset, pattern, patternLen);
            out.rxMsgPoolUsed = uint16_t(offset + patternLen);
            s.rxMsgOffset = uint16_t(offset);
            s.rxMsgLen = patternLen;
            s.rxChIndex = ch;
            s.rxIdIndex = id;
            s.rxCsIndex = cs;
            s.rxVvIndex = vv;
            s.rxVvIndex2 = vv2;
            break;
        }
        case kSlotRxEncoding:
            s.rxEncoding = CcEncoding(nameIndex(kEncodings, val));
            break;
        case kSlotSkipRecall: setBit(s.flags, 0x01, parseInt(val, 0, 1) != 0); break;   // bit 0: skip bulk preset recall
        case kSlotSigned: setBit(s.flags, 0x02, parseInt(val, 0, 1) != 0); break;        // bit 1: signed bipolar display
        case kSlotOptionsFrom: {
            const int ref = parseInt(val, 0, int(kCcTemplateMaxSlots) - 1);
            if (ref >= 0 && out.slots[ref].optionsOffset != 0xFFFF) {
                s.optionsOffset = out.slots[ref].optionsOffset;
                s.optionCount = out.slots[ref].optionCount;
            }
            break;
        }
        default: break;
    }
    return true;
}

// "v12" -> 12 (0..kCcTemplateMaxSlots-1); false for any other key.
bool presetSlotKey(const char* key, int* slot) {
    if (key[0] != 'v' || key[1] < '0' || key[1] > '9') return false;
    const char* end = nullptr;
    const long v = parseDecimal(key + 1, &end);
    if (*end != 0 || v >= kCcTemplateMaxSlots) return false;
    *slot = int(v);
    return true;
}

// "m0" -> 0 (0..kCcTemplateMaxMacros-1); false for any other key.
bool presetMacroKey(const char* key, int* macro) {
    if (key[0] != 'm' || key[1] < '0' || key[1] > '9') return false;
    const char* end = nullptr;
    const long v = parseDecimal(key + 1, &end);
    if (*end != 0 || v < 0 || v >= kCcTemplateMaxMacros) return false;
    *macro = int(v);
    return true;
}

enum MacroPresetField : uint8_t { kMacroPresetName, kMacroPresetBipolar, kMacroPresetTarget };

bool macroPresetDefKey(const char* key, int* macro, MacroPresetField* field, int* target) {
    if (key[0] != 'm' || key[1] < '0' || key[1] > '9' || key[2] != '_') return false;
    const int idx = key[1] - '0';
    if (idx >= kCcTemplateMaxMacros) return false;
    const char* suffix = key + 3;
    if (std::strcmp(suffix, "name") == 0) {
        *field = kMacroPresetName;
    } else if (std::strcmp(suffix, "bi") == 0) {
        *field = kMacroPresetBipolar;
    } else if (suffix[0] == 't' && suffix[1] >= '0' && suffix[1] < '0' + kCcMacroMaxTargets &&
               suffix[2] == 0) {
        *field = kMacroPresetTarget;
        *target = suffix[1] - '0';
    } else {
        return false;
    }
    *macro = idx;
    return true;
}

void skipHorizontalSpace(const char*& p) {
    while (*p == ' ' || *p == '\t') ++p;
}

// Parse "slot:amount" or legacy "slot:min..max" into a target.
void parseMacroTarget(const char* val, CcMacroTarget& out) {
    out = CcMacroTarget{};
    const char* end = nullptr;
    const long slot = parseDecimal(val, &end);
    if (end == val || slot < 0 || slot >= kCcTemplateMaxSlots) return;
    skipHorizontalSpace(end);

    int32_t amount = 100;
    if (*end != 0) {
        if (*end != ':') return;
        const char* value = end + 1;
        const long first = parseDecimal(value, &end);
        if (end == value) return;
        skipHorizontalSpace(end);
        if (end[0] == '.' && end[1] == '.') {
            const char* high = end + 2;
            const long last = parseDecimal(high, &end);
            if (end == high) return;
            skipHorizontalSpace(end);
            if (*end != 0) return;
            const int32_t span = int32_t(last - first);
            amount = (span * 100 + (span >= 0 ? 63 : -63)) / 127;
        } else {
            if (*end != 0) return;
            amount = first;
        }
    }

    out.slot = uint8_t(slot);
    out.amount = int8_t(amount < -100 ? -100 : (amount > 100 ? 100 : amount));
}

void applyMacroKey(CcMacro& m, const char* key, const char* val) {
    if (std::strcmp(key, "label") == 0) {
        copyStr(m.label, sizeof(m.label), val);
    } else if (std::strcmp(key, "default") == 0) {
        m.defaultVal = uint8_t(parseInt(val, 0, 127));
    } else if (std::strcmp(key, "bipolar") == 0) {
        m.bipolar = parseInt(val, 0, 1) != 0;
    } else if (std::strncmp(key, "target", 6) == 0 && key[6] >= '0' &&
               key[6] < '0' + kCcMacroMaxTargets && key[7] == 0) {
        CcMacroTarget target;
        parseMacroTarget(val, target);
        if (target.slot != 0xFF)
            m.targets[key[6] - '0'] = target;
    }
}

// 6 KB template in .sdram_bss on the device (stack headroom, core/sdram_bss.h).
// Zero-initialised: a zero template is hidden (valid == false) until
// App::boot() calls resetCcTemplate(). The audio block (Sequencer::sendCcFx)
// reads one slot of it per CC FX, from the same SDRAM as the pattern data.
OT_SDRAM_BSS alignas(CcTemplate) unsigned char gCcTemplateStorage[sizeof(CcTemplate)];

}  // namespace

bool eqAsciiCI(const char* a, const char* b) {
    while (*a && *b) {
        char ca = *a++, cb = *b++;
        if (ca >= 'A' && ca <= 'Z') ca = char(ca - 'A' + 'a');
        if (cb >= 'A' && cb <= 'Z') cb = char(cb - 'A' + 'a');
        if (ca != cb) return false;
    }
    return *a == *b;
}

bool endsWithAsciiCI(const char* s, const char* suffix) {
    const size_t sl = std::strlen(s), xl = std::strlen(suffix);
    return sl >= xl && eqAsciiCI(s + sl - xl, suffix);
}

size_t stripSuffixAsciiCI(const char* in, const char* suffix, char* out, size_t cap) {
    if (!out || cap == 0) return 0;
    size_t n = std::strlen(in);
    if (endsWithAsciiCI(in, suffix)) n -= std::strlen(suffix);
    if (n >= cap) n = cap - 1;
    std::memcpy(out, in, n);
    out[n] = '\0';
    return n;
}

size_t appendStr(char* out, size_t cap, size_t n, const char* s) {
    if (n >= cap) return n;
    for (; *s; ++s) {
        if (n + 1 >= cap) {
            out[n] = '\0';
            return cap;
        }
        out[n++] = *s;
    }
    out[n] = '\0';
    return n;
}

size_t appendUInt(char* out, size_t cap, size_t n, unsigned v) {
    char digits[11];
    char* p = digits + sizeof(digits) - 1;
    *p = '\0';
    do {
        *--p = char('0' + v % 10);
        v /= 10;
    } while (v);
    return appendStr(out, cap, n, p);
}

void resetCcTemplate(CcTemplate& t) {
    t.ownerChannel = kNone;
    t.valid = false;
    fence();
    std::memset(t.name, 0, sizeof(t.name));
    t.channelBase = 0;
    t.deviceId = -1;
    for (CcSlot& s : t.slots) s = CcSlot{};
    t.slotCount = 0;
    std::memset(t.values, 0, sizeof(t.values));
    std::memset(t.groupNames, 0, sizeof(t.groupNames));
    t.groupCount = 0;
    std::memset(t.optionPool, 0, sizeof(t.optionPool));
    t.optionPoolUsed = 0;
    std::memset(t.rxMsgPool, 0, sizeof(t.rxMsgPool));
    t.rxMsgPoolUsed = 0;
    for (CcMacro& m : t.macros) m = CcMacro{};
    t.macroCount = 0;
    t.macroConfigMask = 0;
    std::memset(t.macroValues, 0, sizeof(t.macroValues));
    std::memset(t.dumpReq, 0, sizeof(t.dumpReq));
    t.dumpReqLen = 0;
    t.dumpReqChIndex = t.dumpReqIdIndex = t.dumpReqCsIndex = kNone;
    t.dumpReqChecksum = CcChecksum::kNone;
    std::memset(t.dumpHeader, 0, sizeof(t.dumpHeader));
    t.dumpHeaderLen = 0;
    t.dumpLen = 0;
    t.flags = {};
    fence();
}

int32_t scaleCcSlotValue(const CcSlot& slot, uint8_t uiValue) {
    const int32_t span = int32_t(slot.max) - int32_t(slot.min);
    const int32_t rounded = (span >= 0) ? 63 : -63;
    return int32_t(slot.min) + (int32_t(uiValue) * span + rounded) / 127;
}

uint8_t unscaleCcSlotValue(const CcSlot& slot, int32_t rawMidiVal) {
    const int32_t span = int32_t(slot.max) - int32_t(slot.min);
    if (span == 0) return 0;
    const int32_t num = (rawMidiVal - int32_t(slot.min)) * 127;
    const int32_t absHalf = (span > 0 ? span : -span) / 2;
    const int32_t ui = (num >= 0 ? (num + absHalf) : (num - absHalf)) / span;
    if (ui <= 0) return 0;
    if (ui >= 127) return 127;
    return uint8_t(ui);
}

bool parseCcTemplate(const char* text, size_t len, CcTemplate& out) {
    resetCcTemplate(out);
    out.macroCount = kCcTemplateMaxMacros;
    for (int i = 0; i < kCcTemplateMaxMacros; ++i) {
        CcMacro& macro = out.macros[i];
        macro.valid = true;
        size_t n = appendStr(macro.label, sizeof(macro.label), 0, "Macro ");
        appendUInt(macro.label, sizeof(macro.label), n, unsigned(i + 1));
    }

    const char* p = text;
    const char* end = text + len;
    CcSlot* curSlot = nullptr;
    CcMacro* curMacro = nullptr;
    bool inSynth = false;
    char line[kMaxLine];

    while (char* s = nextLine(p, end, line, sizeof(line))) {
        if (*s == 0) continue;

        if (*s == '[') {
            const char* section = sectionName(s);
            if (!section) continue;
            if (std::strcmp(section, "synth") == 0) {
                inSynth = true;
                curSlot = nullptr;
                curMacro = nullptr;
            } else {
                // Keys of an unusable section header must not leak into the
                // previous slot.
                inSynth = false;
                curSlot = nullptr;
                curMacro = nullptr;
                if (std::strncmp(section, "slot.", 5) == 0) {
                    const char* num = section + 5;
                    if (*num < '0' || *num > '9') continue;
                    const int slotNum = parseInt(num, 0, 1000);
                    if (slotNum >= kCcTemplateMaxSlots) continue;
                    curSlot = &out.slots[slotNum];
                    *curSlot = CcSlot{};
                    curSlot->valid = true;
                    if (uint8_t(slotNum + 1) > out.slotCount) out.slotCount = uint8_t(slotNum + 1);
                } else if (std::strncmp(section, "macro.", 6) == 0) {
                    const char* num = section + 6;
                    if (*num < '0' || *num > '9') continue;
                    const char* numEnd = nullptr;
                    const long macroNum = parseDecimal(num, &numEnd);
                    if (*numEnd != 0 || macroNum < 0 || macroNum >= kCcTemplateMaxMacros) continue;
                    curMacro = &out.macros[macroNum];
                    out.macroConfigMask |= uint8_t(1u << macroNum);
                }
            }
            continue;
        }

        char *key, *val;
        if (!splitKeyValue(s, &key, &val)) continue;
        if (inSynth) applySynthKey(out, key, val);
        else if (curSlot && !applySlotKey(out, *curSlot, key, val)) {
            resetCcTemplate(out);
            return false;
        }
        else if (curMacro) applyMacroKey(*curMacro, key, val);
    }

    if (out.slotCount == 0) {
        resetCcTemplate(out);
        return false;
    }
    for (int i = 0; i < int(out.slotCount); ++i) {
        CcSlot& s = out.slots[i];
        if (!s.valid) continue;
        // Determine the valid range based on mode and encoding.
        const bool is14Bit =
            ((s.mode == CcSlotMode::Nrpn || s.mode == CcSlotMode::Rpn) && s.nrpn14Bit);
        bool isSysex = s.mode == CcSlotMode::SysEx;
        const bool rxHasValue = s.rxMsgLen != 0 || s.rxOffset >= 0;
        const bool rx14Bit = rxHasValue && s.rxEncoding == CcEncoding::Bit14;
        const bool rxNibble = rxHasValue &&
                              (s.rxEncoding == CcEncoding::NibLoHi || s.rxEncoding == CcEncoding::NibHiLo);
        if (is14Bit || rx14Bit || (isSysex && s.encoding == CcEncoding::Bit14)) {
            // 14-bit parameter data uses the full 0..16383 range.
            if (s.min < 0) s.min = 0; else if (s.min > 16383) s.min = 16383;
            if (s.max < 0) s.max = 0; else if (s.max > 16383) s.max = 16383;
        } else if (rxNibble ||
                   (isSysex && (s.encoding == CcEncoding::NibLoHi || s.encoding == CcEncoding::NibHiLo))) {
            // Split nibbles encode an 8-bit value in 0..255.
            if (s.min < 0) s.min = 0; else if (s.min > 255) s.min = 255;
            if (s.max < 0) s.max = 0; else if (s.max > 255) s.max = 255;
        } else {
            // CC, 7-bit NRPN/RPN, and other single-data-byte modes.
            if (s.min < 0) s.min = 0; else if (s.min > 127) s.min = 127;
            if (s.max < 0) s.max = 0; else if (s.max > 127) s.max = 127;
        }
    }

    // Deferred fallback for slots that omit group=: run after all [slot.N]
    // sections so key order inside a section never matters. Falls back to
    // "CC" (mode=cc) or "Voice" (mode=sysex), interning the label.
    for (int i = 0; i < kCcTemplateMaxSlots; ++i) {
        CcSlot& s = out.slots[i];
        if (!s.valid) continue;
        if (s.group == kCcGroupUnset) {
            const char* fallback = (s.mode == CcSlotMode::Cc) ? "CC" : "Voice";
            s.group = internGroupName(out, fallback);
        }
        s.type = uint8_t(ccSlotControlType(out, uint8_t(i)));
        out.values[i] = s.defaultVal;
    }
    for (int i = 0; i < kCcTemplateMaxMacros; ++i) {
        CcMacro& macro = out.macros[i];
        if (!macro.valid) continue;
        if (!macro.label[0]) {
            size_t n = appendStr(macro.label, sizeof(macro.label), 0, "Macro ");
            appendUInt(macro.label, sizeof(macro.label), n, unsigned(i + 1));
        }
        CcMacroTarget targets[kCcMacroMaxTargets];
        std::memcpy(targets, macro.targets, sizeof(targets));
        for (CcMacroTarget& target : macro.targets) target = CcMacroTarget{};
        for (const CcMacroTarget& target : targets) {
            if (target.slot < out.slotCount && out.slots[target.slot].valid)
                setCcMacroTarget(macro, ccMacroTargetCount(macro), target.slot, target.amount);
        }
        out.macroValues[i] = macro.bipolar ? 64 : macro.defaultVal;
    }

    fence();
    out.valid = true;
    return true;
}

// Checksum over msg[start..end], skipping `skip`.
uint8_t ccChecksum(const uint8_t* msg, int start, int end, int skip, CcChecksum checksum);

uint8_t buildCcMessage(const CcTemplate& tmpl, uint8_t slot, uint8_t channel,
                       uint8_t value, uint8_t* out, uint8_t cap) {
    if (slot >= tmpl.slotCount || slot >= kCcTemplateMaxSlots) return 0;
    const CcSlot& s = tmpl.slots[slot];
    if (!s.valid || s.mode != CcSlotMode::SysEx) return 0;   // CC has its own packet
    if (s.msgLen == 0 || s.msgLen > kMaxMsg || cap < s.msgLen) return 0;

    const uint8_t chByte = uint8_t((channel + tmpl.channelBase) & 0x7F);
    const uint8_t idByte = tmpl.deviceId >= 0 ? uint8_t(tmpl.deviceId & 0x7F) : 0;

    // Scale UI value (0..127) onto the slot's min..max range (signed math).
    const int32_t scaled = scaleCcSlotValue(s, value);
    const uint8_t n = s.msgLen;
    for (uint8_t i = 0; i < n; ++i) {
        uint8_t b = s.msg[i];
        if (i == s.chIndex) b = chByte;
        else if (i == s.idIndex) b = idByte;
        else if (i == s.csIndex) b = 0;
        else if (i == s.vvIndex) {
            // First value byte: encoding-dependent split of the scaled value.
            switch (s.encoding) {
                case CcEncoding::Bit14:      b = uint8_t((scaled >> 7) & 0x7F); break;
                case CcEncoding::NibLoHi:    b = uint8_t(scaled & 0x0F); break;
                case CcEncoding::NibHiLo:    b = uint8_t((scaled >> 4) & 0x0F); break;
                default:                     b = uint8_t(scaled & 0x7F); break;
            }
        } else if (i == s.vvIndex2) {
            // Second value byte.
            switch (s.encoding) {
                case CcEncoding::Bit14:      b = uint8_t(scaled & 0x7F); break;
                case CcEncoding::NibLoHi:    b = uint8_t((scaled >> 4) & 0x0F); break;
                case CcEncoding::NibHiLo:    b = uint8_t(scaled & 0x0F); break;
                default:                     b = uint8_t(scaled & 0x7F); break;
            }
        }
        out[i] = b;
    }

    if (s.checksum != CcChecksum::kNone && s.csIndex < n) {
        // Default range skips the F0 / F7 framing bytes.
        int start = s.csStart >= 0 ? s.csStart : (out[0] == 0xF0 ? 1 : 0);
        int last = s.csEnd >= 0 ? s.csEnd : ((n > 1 && out[n - 1] == 0xF7) ? int(n) - 2 : int(n) - 1);
        if (last >= int(n)) last = int(n) - 1;
        out[s.csIndex] = ccChecksum(out, start, last, s.csIndex, s.checksum);
    }
    return n;
}

// Checksum over msg[start..end], skipping `skip`.
uint8_t ccChecksum(const uint8_t* msg, int start, int end, int skip, CcChecksum checksum) {
    uint32_t sum = 0;
    uint32_t xsum = 0;
    for (int i = start; i <= end; ++i) {
        if (i == skip) continue;
        sum += msg[i];
        xsum ^= msg[i];
    }
    switch (checksum) {
        case CcChecksum::kRoland:
        case CcChecksum::kYamaha: return uint8_t((128u - (sum & 0x7Fu)) & 0x7Fu);
        case CcChecksum::kWaldorf: return uint8_t(sum & 0x7Fu);
        case CcChecksum::kXor: return uint8_t(xsum & 0x7Fu);
        default: return 0;
    }
}

uint8_t buildCcDumpRequest(const CcTemplate& tmpl, uint8_t channel, uint8_t* out, uint8_t cap) {
    if (!tmpl.valid || !out || tmpl.dumpReqLen == 0 || tmpl.dumpReqLen > sizeof(tmpl.dumpReq) ||
        cap < tmpl.dumpReqLen || channel >= 16)
        return 0;
    std::memcpy(out, tmpl.dumpReq, tmpl.dumpReqLen);
    if (tmpl.dumpReqChIndex < tmpl.dumpReqLen)
        out[tmpl.dumpReqChIndex] = uint8_t((channel + tmpl.channelBase) & 0x7F);
    if (tmpl.dumpReqIdIndex < tmpl.dumpReqLen)
        out[tmpl.dumpReqIdIndex] = tmpl.deviceId >= 0 ? uint8_t(tmpl.deviceId & 0x7F) : 0;
    if (tmpl.dumpReqCsIndex < tmpl.dumpReqLen && tmpl.dumpReqChecksum != CcChecksum::kNone) {
        const int start = out[0] == 0xF0 ? 1 : 0;
        const int end = tmpl.dumpReqLen > 1 && out[tmpl.dumpReqLen - 1] == 0xF7
                            ? int(tmpl.dumpReqLen) - 2
                            : int(tmpl.dumpReqLen) - 1;
        out[tmpl.dumpReqCsIndex] = ccChecksum(out, start, end, tmpl.dumpReqCsIndex, tmpl.dumpReqChecksum);
    }
    return tmpl.dumpReqLen;
}

namespace {

bool validSysExPacket(const uint8_t* data, size_t len) {
    if (!data || len < 2 || data[0] != 0xF0 || data[len - 1] != 0xF7) return false;
    for (size_t i = 1; i + 1 < len; ++i)
        if (data[i] & 0x80) return false;
    return true;
}

bool decodeCcEncoding(CcEncoding encoding, const uint8_t* data, size_t dataEnd,
                      size_t offset, int32_t* raw) {
    if (!data || !raw || offset >= dataEnd) return false;
    const uint8_t first = data[offset];
    if (first & 0x80) return false;
    switch (encoding) {
        case CcEncoding::Bit7:
            *raw = first;
            return true;
        case CcEncoding::Bit14:
        case CcEncoding::NibLoHi:
        case CcEncoding::NibHiLo: {
            if (offset + 1 >= dataEnd) return false;
            const uint8_t second = data[offset + 1];
            if (second & 0x80) return false;
            if (encoding == CcEncoding::Bit14)
                *raw = (int32_t(first) << 7) | second;
            else if (first > 0x0F || second > 0x0F)
                return false;
            else if (encoding == CcEncoding::NibLoHi)
                *raw = first | (int32_t(second) << 4);
            else
                *raw = (int32_t(first) << 4) | second;
            return true;
        }
    }
    return false;
}

bool matchesSingleSysEx(const CcTemplate& tmpl, const CcSlot& slot,
                        const uint8_t* data, size_t len, uint8_t* value, bool ignoreChannel) {
    const bool usesRx = slot.rxMsgOffset != 0xFFFF && slot.rxMsgLen != 0;
    if (usesRx && size_t(slot.rxMsgOffset) + slot.rxMsgLen > sizeof(tmpl.rxMsgPool)) return false;
    const uint8_t* pattern = usesRx ? tmpl.rxMsgPool + slot.rxMsgOffset : slot.msg;
    const uint8_t patternLen = usesRx ? slot.rxMsgLen : slot.msgLen;
    const uint8_t chIdx = usesRx ? slot.rxChIndex : slot.chIndex;
    const uint8_t idIdx = usesRx ? slot.rxIdIndex : slot.idIndex;
    const uint8_t vvIdx = usesRx ? slot.rxVvIndex : slot.vvIndex;
    const uint8_t vvIdx2 = usesRx ? slot.rxVvIndex2 : slot.vvIndex2;
    const uint8_t csIdx = usesRx ? slot.rxCsIndex : slot.csIndex;
    const CcEncoding encoding = usesRx ? slot.rxEncoding : slot.encoding;
    if ((!usesRx && slot.mode != CcSlotMode::SysEx) || patternLen < 2 ||
        pattern[0] != 0xF0 || pattern[patternLen - 1] != 0xF7 || patternLen != len ||
        vvIdx >= patternLen)
        return false;

    uint8_t channel = tmpl.ownerChannel < 16 ? tmpl.ownerChannel : 0;
    if (slot.channel) channel = uint8_t(slot.channel - 1);
    if (!ignoreChannel && chIdx < patternLen && data[chIdx] != uint8_t((channel + tmpl.channelBase) & 0x7F))
        return false;
    if (idIdx < patternLen &&
        data[idIdx] != (tmpl.deviceId >= 0 ? uint8_t(tmpl.deviceId & 0x7F) : 0))
        return false;

    for (uint8_t i = 0; i < patternLen; ++i) {
        if (i == chIdx || i == idIdx || i == vvIdx || i == vvIdx2 || i == csIdx) continue;
        if (pattern[i] != data[i]) return false;
    }
    if (!usesRx && csIdx < patternLen && slot.checksum != CcChecksum::kNone) {
        const int start = slot.csStart >= 0 ? slot.csStart : 1;
        const int end = slot.csEnd >= 0 ? slot.csEnd : int(len) - 2;
        if (end < start || end >= int(len) || data[csIdx] != ccChecksum(data, start, end, csIdx, slot.checksum))
            return false;
    }

    int32_t raw = 0;
    if (encoding == CcEncoding::Bit7) {
        raw = data[vvIdx];
    } else {
        if (vvIdx2 >= patternLen) return false;
        const uint8_t first = data[vvIdx];
        const uint8_t second = data[vvIdx2];
        if (encoding == CcEncoding::Bit14) {
            raw = (int32_t(first) << 7) | second;
        } else {
            if (first > 0x0F || second > 0x0F) return false;
            raw = encoding == CcEncoding::NibLoHi
                      ? int32_t(first) | (int32_t(second) << 4)
                      : (int32_t(first) << 4) | second;
        }
    }
    *value = unscaleCcSlotValue(slot, raw);
    return true;
}

}  // namespace

bool applyCcSysExRx(CcTemplate& tmpl, const uint8_t* data, size_t len,
                    bool* matched, bool ignoreChannel) {
    if (matched) *matched = false;
    if (!tmpl.valid || !validSysExPacket(data, len)) return false;
    bool changed = false;
    bool isBulk = tmpl.dumpHeaderLen != 0 && len >= tmpl.dumpHeaderLen &&
                  (tmpl.dumpLen == 0 || len == tmpl.dumpLen);
    if (isBulk) {
        for (uint8_t i = 0; i < tmpl.dumpHeaderLen; ++i)
            if (data[i] != tmpl.dumpHeader[i]) { isBulk = false; break; }
    }
    if (isBulk) {
        for (uint16_t i = 0; i < tmpl.slotCount; ++i) {
            CcSlot& slot = tmpl.slots[i];
            if (!slot.valid || slot.rxOffset < 0) continue;
            int32_t raw = 0;
            if (!decodeCcEncoding(slot.rxEncoding, data, len - 1, size_t(slot.rxOffset), &raw)) continue;
            if (matched) *matched = true;
            const uint8_t value = unscaleCcSlotValue(slot, raw);
            if (tmpl.values[i] != value) {
                tmpl.values[i] = value;
                changed = true;
            }
        }
        return changed;
    }

    for (uint16_t i = 0; i < tmpl.slotCount; ++i) {
        CcSlot& slot = tmpl.slots[i];
        if (!slot.valid) continue;
        uint8_t value = 0;
        if (matchesSingleSysEx(tmpl, slot, data, len, &value, ignoreChannel)) {
            if (matched) *matched = true;
            if (tmpl.values[i] != value) {
                tmpl.values[i] = value;
                changed = true;
            }
        }
    }
    return changed;
}

bool emitCcSlotPackets(const CcTemplate& t, uint8_t slot, uint8_t channel, uint8_t value, CcPacketFn send,
                       void* ctx) {
    if (!t.valid || slot >= t.slotCount) return false;
    const CcSlot& s = t.slots[slot];
    if (!s.valid) return false;
    if (s.channel >= 1 && s.channel <= 16) channel = uint8_t(s.channel - 1);
    channel &= 0x0F;
    value &= 0x7F;
    switch (s.mode) {
        case CcSlotMode::Cc: {
            const uint8_t valByte = uint8_t(scaleCcSlotValue(s, value) & 0x7F);
            const uint8_t msg[3] = {uint8_t(0xB0 | channel), uint8_t(s.cc & 0x7F), valByte};
            send(ctx, msg, 3);
            return true;
        }
        case CcSlotMode::Nrpn: {
            int32_t val = scaleCcSlotValue(s, value);
            uint8_t msb = 0, lsb = 0;
            if (s.nrpn14Bit) {
                if (val < 0) val = 0;
                else if (val > 16383) val = 16383;
                msb = uint8_t((val >> 7) & 0x7F);
                lsb = uint8_t(val & 0x7F);
            } else {
                if (val < 0) val = 0;
                else if (val > 127) val = 127;
                msb = uint8_t(val & 0x7F);
            }
            const uint8_t pairs[4][2] = {{99, s.nrpnMsb}, {98, s.nrpnLsb}, {6, msb}, {38, lsb}};
            for (int i = 0; i < (s.nrpn14Bit ? 4 : 3); ++i) {
                const uint8_t msg[3] = {uint8_t(0xB0 | channel), pairs[i][0], pairs[i][1]};
                send(ctx, msg, 3);
            }
            return true;
        }
        case CcSlotMode::Rpn: {
            int32_t val = scaleCcSlotValue(s, value);
            uint8_t msb = 0, lsb = 0;
            if (s.nrpn14Bit) {
                if (val < 0) val = 0;
                else if (val > 16383) val = 16383;
                msb = uint8_t((val >> 7) & 0x7F);
                lsb = uint8_t(val & 0x7F);
            } else {
                if (val < 0) val = 0;
                else if (val > 127) val = 127;
                msb = uint8_t(val & 0x7F);
            }
            // RPN uses CC 101 (MSB) and CC 100 (LSB) instead of NRPN's 99/98.
            const uint8_t pairs[4][2] = {{101, s.nrpnMsb}, {100, s.nrpnLsb}, {6, msb}, {38, lsb}};
            for (int i = 0; i < (s.nrpn14Bit ? 4 : 3); ++i) {
                const uint8_t msg[3] = {uint8_t(0xB0 | channel), pairs[i][0], pairs[i][1]};
                send(ctx, msg, 3);
            }
            return true;
        }
        case CcSlotMode::SysEx:
            break;
    }
    uint8_t buf[32];
    const uint8_t len = buildCcMessage(t, slot, channel, value, buf, sizeof(buf));
    if (len == 0) return false;
    send(ctx, buf, len);
    return true;
}

namespace {

bool ccSlotOnChannel(const CcTemplate& tmpl, const CcSlot& slot, uint8_t channel) {
    if (slot.channel == 0) return tmpl.ownerChannel == channel;
    return slot.channel <= 16 && uint8_t(slot.channel - 1) == channel;
}

}  // namespace

int findCcSlotByCc(const CcTemplate& tmpl, uint8_t ch, uint8_t cc) {
    if (!tmpl.valid || ch > 15 || cc > 127) return -1;
    for (int i = 0; i < int(tmpl.slotCount) && i < kCcTemplateMaxSlots; ++i) {
        const CcSlot& slot = tmpl.slots[i];
        if (slot.valid && slot.mode == CcSlotMode::Cc && slot.cc == cc && ccSlotOnChannel(tmpl, slot, ch))
            return i;
    }
    return -1;
}

int findCcSlotByNrpn(const CcTemplate& tmpl, uint8_t ch, bool isRpn, uint8_t msb, uint8_t lsb) {
    if (!tmpl.valid || ch > 15 || msb > 127 || lsb > 127) return -1;
    const CcSlotMode mode = isRpn ? CcSlotMode::Rpn : CcSlotMode::Nrpn;
    for (int i = 0; i < int(tmpl.slotCount) && i < kCcTemplateMaxSlots; ++i) {
        const CcSlot& slot = tmpl.slots[i];
        if (slot.valid && slot.mode == mode && slot.nrpnMsb == msb && slot.nrpnLsb == lsb &&
            ccSlotOnChannel(tmpl, slot, ch))
            return i;
    }
    return -1;
}

const char* ccMacroLabel(const CcTemplate& tmpl, uint8_t macroIdx) {
    if (!tmpl.valid || macroIdx >= kCcTemplateMaxMacros || !tmpl.macros[macroIdx].valid) return nullptr;
    return tmpl.macros[macroIdx].label[0] ? tmpl.macros[macroIdx].label : nullptr;
}

int ccMacroTargetCount(const CcMacro& macro) {
    int count = 0;
    for (int i = 0; i < kCcMacroMaxTargets; ++i) {
        if (macro.targets[i].slot == 0xFF) break;
        ++count;
    }
    return count;
}

int setCcMacroTarget(CcMacro& macro, int k, int slot, int8_t amount) {
    int count = ccMacroTargetCount(macro);
    if (k < 0) return -1;
    amount = int8_t(amount < -100 ? -100 : (amount > 100 ? 100 : amount));
    int at = k;
    if (k >= count) {
        if (slot < 0 || slot >= kCcTemplateMaxSlots || count >= kCcMacroMaxTargets) return -1;
        at = count;
        macro.targets[at].slot = uint8_t(slot);
        macro.targets[at].amount = amount;
        ++count;
    } else {
        if (macro.targets[k].slot == 0xFF) macro.targets[k].amount = amount;
        macro.targets[k].slot = (slot >= 0 && slot < kCcTemplateMaxSlots) ? uint8_t(slot) : 0xFF;
    }
    int write = 0;
    for (int i = 0; i < count; ++i) {
        if (macro.targets[i].slot == 0xFF) {
            if (i < at) --at;
            continue;
        }
        macro.targets[write++] = macro.targets[i];
    }
    for (int i = write; i < kCcMacroMaxTargets; ++i) macro.targets[i] = CcMacroTarget{};
    return slot >= 0 && slot < kCcTemplateMaxSlots ? at : -1;
}

uint8_t evalCcMacroTarget(const CcMacro& macro, const CcMacroTarget& target, uint8_t macroValue) {
    const int32_t value = int32_t(macroValue & 0x7F);
    const int32_t amount = target.amount < -100 ? -100 : (target.amount > 100 ? 100 : target.amount);
    int32_t out = 0;
    if (macro.bipolar) {
        out = 64 + ((value - 64) * amount) / 100;
    } else if (amount >= 0) {
        out = (value * amount) / 100;
    } else {
        out = 127 + (value * amount) / 100;
    }
    if (out <= 0) return 0;
    if (out >= 127) return 127;
    return uint8_t(out);
}

bool emitCcMacroPackets(CcTemplate& t, uint8_t macroIdx, uint8_t channel, uint8_t value, CcPacketFn send,
                        void* ctx) {
    if (!t.valid || macroIdx >= kCcTemplateMaxMacros || !t.macros[macroIdx].valid) return false;
    value &= 0x7F;
    t.macroValues[macroIdx] = value;
    bool any = false;
    const CcMacro& macro = t.macros[macroIdx];
    for (const CcMacroTarget& target : macro.targets) {
        if (target.slot >= t.slotCount || !t.slots[target.slot].valid) continue;
        const uint8_t targetValue = evalCcMacroTarget(macro, target, value);
        t.values[target.slot] = targetValue;
        if (emitCcSlotPackets(t, target.slot, channel, targetValue, send, ctx)) any = true;
    }
    return any;
}

const char* ccSlotLabel(const CcTemplate& tmpl, uint8_t slot) {
    if (slot >= tmpl.slotCount || slot >= kCcTemplateMaxSlots) return nullptr;
    if (!tmpl.slots[slot].valid) return nullptr;
    return tmpl.slots[slot].label[0] ? tmpl.slots[slot].label : nullptr;
}

int ccFieldSlot(const CcTemplate& tmpl, uint8_t ccValue, uint8_t letter) {
    if (ccValue == kTemplateProgramSlot) return -1;   // built-in Program Change sentinel
    if (ccSlotLabel(tmpl, ccValue)) return ccValue;
    if (ccSlotLabel(tmpl, letter)) return letter;
    return -1;
}

const char* ccGroupLabel(const CcTemplate& tmpl, uint8_t groupIdx) {
    if (groupIdx >= tmpl.groupCount || groupIdx >= kCcTemplateMaxGroups) return "";
    return tmpl.groupNames[groupIdx];
}

CcControlType ccSlotControlType(const CcTemplate& tmpl, uint8_t slot) {
    const CcSlot& s = tmpl.slots[slot];
    if (s.type != uint8_t(CcControlType::kUnset)) return CcControlType(s.type);
    if (s.optionsOffset != 0xFFFF) return CcControlType::Enum;
    if (s.min == 0 && s.max == 1) return CcControlType::Toggle;
    return CcControlType::Range;
}

int ccSlotOptionCount(const CcTemplate& tmpl, uint8_t slot) {
    const CcSlot& s = tmpl.slots[slot];
    if (ccSlotControlType(tmpl, slot) != CcControlType::Enum) return 0;
    return int(s.optionCount);
}

bool ccSlotOptionLabel(const CcTemplate& tmpl, uint8_t slot, int idx, char* out, size_t cap) {
    if (!out || cap == 0) return false;
    out[0] = '\0';
    const CcSlot& s = tmpl.slots[slot];
    if (idx < 0 || idx >= int(s.optionCount) ||
        ccSlotControlType(tmpl, slot) != CcControlType::Enum) return false;
    const char* p = tmpl.optionPool + s.optionsOffset;
    for (int i = 0; i < idx && *p; ++i) {
        while (*p && *p != '|') ++p;
        if (*p == '|') ++p;
    }
    if (*p == '\0') return false;
    size_t n = 0;
    while (p[n] != '\0' && p[n] != '|' && n + 1 < cap) {
        out[n] = p[n];
        ++n;
    }
    out[n] = '\0';
    return true;
}

// Rounded so every index round-trips through ccSlotIndexToValue().
int ccSlotValueToIndex(const CcTemplate& tmpl, uint8_t slot, uint8_t value) {
    const int n = ccSlotOptionCount(tmpl, slot);
    if (n <= 1) return 0;
    const int idx = (int(value) * (n - 1) + 63) / 127;
    return idx < n ? idx : n - 1;
}

uint8_t ccSlotIndexToValue(const CcTemplate& tmpl, uint8_t slot, int idx) {
    const int n = ccSlotOptionCount(tmpl, slot);
    if (n <= 1) return 0;
    idx = idx < 0 ? 0 : (idx > n - 1 ? n - 1 : idx);
    return uint8_t((idx * 127 + (n - 1) / 2) / (n - 1));
}

bool parseCcPreset(const char* text, size_t len, CcPreset& out) {
    out = CcPreset{};

    const char* p = text;
    const char* end = text + len;
    bool inPreset = false;
    bool sawPreset = false;
    char line[kMaxLine];

    while (char* s = nextLine(p, end, line, sizeof(line))) {
        if (*s == 0) continue;

        if (*s == '[') {
            if (const char* section = sectionName(s)) {
                inPreset = (std::strcmp(section, "preset") == 0);
                sawPreset = sawPreset || inPreset;
            }
            continue;
        }
        if (!inPreset) continue;

        char *key, *val;
        if (!splitKeyValue(s, &key, &val)) continue;

        int slot = 0, macro = 0, targetIdx = 0;
        MacroPresetField macroField = kMacroPresetName;
        if (std::strcmp(key, "template") == 0) {
            copyStr(out.name, sizeof(out.name), val);   // stem validation is done by the caller
        } else if (presetSlotKey(key, &slot)) {
            out.values[slot] = uint8_t(parseInt(val, 0, 127));
            out.set(slot);
        } else if (presetMacroKey(key, &slot)) {
            out.macroValues[slot] = uint8_t(parseInt(val, 0, 127));
            out.macroMask |= uint8_t(1u << slot);
        } else if (macroPresetDefKey(key, &macro, &macroField, &targetIdx)) {
            CcMacro& def = out.macroDefs[macro];
            def.valid = true;
            out.macroDefMask |= uint8_t(1u << macro);
            if (macroField == kMacroPresetName) {
                copyStr(def.label, sizeof(def.label), val);
            } else if (macroField == kMacroPresetBipolar) {
                def.bipolar = parseInt(val, 0, 1) != 0;
            } else {
                CcMacroTarget target;
                parseMacroTarget(val, target);
                if (target.slot != 0xFF) def.targets[targetIdx] = target;
            }
        } else if (key[0] == 'c' && key[1] == 'c' && key[2] == '_' && key[3] >= 'a' && key[3] <= 'f' && key[4] == 0) {
            const int n = int(key[3] - 'a');
            out.ccField[n] = uint8_t(parseInt(val, 0, 255));
            out.ccFieldMask |= uint8_t(1u << n);
        } else if (std::strcmp(key, "program") == 0) {
            out.program = uint8_t(parseInt(val, 0, 127));
            out.ccFieldMask |= uint8_t(1u << 6);
        }
    }
    return sawPreset;
}

size_t formatCcPreset(const CcTemplate& tmpl, const char* stem, const uint8_t* ccFields,
                      uint8_t program, char* out, size_t cap) {
    if (!out || cap == 0) return 0;
    size_t n = appendStr(out, cap, 0, "[preset]\ntemplate=");
    n = appendStr(out, cap, n, stem ? stem : "");
    n = appendStr(out, cap, n, "\n");
    for (int i = 0; i < int(tmpl.slotCount) && i < kCcTemplateMaxSlots; ++i) {
        if (!tmpl.slots[i].valid) continue;
        const char* pfx = "v";
        const unsigned vals[2] = {unsigned(i), tmpl.values[i]};
        for (int k = 0; k < 2; ++k) {
            n = appendStr(out, cap, n, pfx);
            n = appendUInt(out, cap, n, vals[k]);
            pfx = "=";
        }
        n = appendStr(out, cap, n, "\n");
    }
    for (int i = 0; i < int(tmpl.macroCount) && i < kCcTemplateMaxMacros; ++i) {
        const CcMacro& macro = tmpl.macros[i];
        if (!macro.valid) continue;
        n = appendStr(out, cap, n, "m");
        n = appendUInt(out, cap, n, unsigned(i));
        n = appendStr(out, cap, n, "=");
        n = appendUInt(out, cap, n, unsigned(tmpl.macroValues[i]));
        n = appendStr(out, cap, n, "\n");
        char defaultLabel[12] = {};
        size_t labelLen = appendStr(defaultLabel, sizeof(defaultLabel), 0, "Macro ");
        appendUInt(defaultLabel, sizeof(defaultLabel), labelLen, unsigned(i + 1));
        const bool hasDefinition =
            (tmpl.macroConfigMask & uint8_t(1u << i)) != 0 ||
            std::strcmp(macro.label, defaultLabel) != 0 || macro.bipolar || ccMacroTargetCount(macro) > 0;
        if (!hasDefinition) continue;
        n = appendStr(out, cap, n, "m");
        n = appendUInt(out, cap, n, unsigned(i));
        n = appendStr(out, cap, n, "_name=");
        n = appendStr(out, cap, n, macro.label);
        n = appendStr(out, cap, n, "\nm");
        n = appendUInt(out, cap, n, unsigned(i));
        n = appendStr(out, cap, n, "_bi=");
        n = appendUInt(out, cap, n, macro.bipolar ? 1u : 0u);
        n = appendStr(out, cap, n, "\n");
        for (int k = 0; k < ccMacroTargetCount(macro); ++k) {
            const CcMacroTarget& target = macro.targets[k];
            n = appendStr(out, cap, n, "m");
            n = appendUInt(out, cap, n, unsigned(i));
            n = appendStr(out, cap, n, "_t");
            n = appendUInt(out, cap, n, unsigned(k));
            n = appendStr(out, cap, n, "=");
            n = appendUInt(out, cap, n, unsigned(target.slot));
            n = appendStr(out, cap, n, ":");
            if (target.amount < 0) {
                n = appendStr(out, cap, n, "-");
                n = appendUInt(out, cap, n, unsigned(-int(target.amount)));
            } else {
                n = appendUInt(out, cap, n, unsigned(target.amount));
            }
            n = appendStr(out, cap, n, "\n");
        }
    }
    // Append cc_a..cc_f (0xFE = Program, 0xFF = unassigned) when present.
    if (ccFields) {
        char key[6] = {'c', 'c', '_', 'a', '=', 0};
        for (int i = 0; i < 6; ++i) {
            if (ccFields[i] == 0xFF) continue;
            key[3] = char('a' + i);
            n = appendStr(out, cap, n, key);
            n = appendUInt(out, cap, n, unsigned(ccFields[i]));
            n = appendStr(out, cap, n, "\n");
        }
    }
    // Append program (0..127) when present (0xFF = Off/omitted).
    if (program != 0xFF) {
        n = appendStr(out, cap, n, "program=");
        n = appendUInt(out, cap, n, unsigned(program));
        n = appendStr(out, cap, n, "\n");
    }

    if (n >= cap) {
        out[0] = '\0';
        return 0;
    }
    return n;
}

CcTemplate& gCcTemplate = *reinterpret_cast<CcTemplate*>(gCcTemplateStorage);

namespace {
std::atomic<bool> gCcTemplateUiDirty{false};
}  // namespace

void markCcTemplateUiDirty() {
    gCcTemplateUiDirty.store(true, std::memory_order_release);
}

bool consumeCcTemplateUiDirty() {
    return gCcTemplateUiDirty.exchange(false, std::memory_order_acq_rel);
}

void constructCcTemplateStorage() {
    ::new (static_cast<void*>(gCcTemplateStorage)) CcTemplate{};
}

}  // namespace ot
