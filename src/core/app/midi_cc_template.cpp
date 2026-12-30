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

constexpr int kMaxLine = 128;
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

// Tokenize the msg string into slot->msg[], recording token positions for
// buildCcMessage(). Every token is exactly one byte of the message, so the
// recorded indices are positions in the transmitted bytes too. A message that
// does not fit is dropped (msgLen = 0): a SysEx cut short would lose its F7.
void parseMsgTokens(const char* val, CcSlot* slot) {
    uint8_t msg[kMaxMsg] = {};
    size_t msgLen = 0;
    bool overflow = false;

    slot->chIndex = slot->idIndex = slot->vvIndex = slot->vvIndex2 = slot->csIndex = kNone;

    const char* p = val;
    while (*p) {
        while (*p == ' ' || *p == '\t') ++p;
        if (*p == 0) break;

        const char* tokStart = p;
        while (*p && *p != ' ' && *p != '\t') ++p;
        size_t tokLen = size_t(p - tokStart);

        char tok[kMaxTok];
        if (tokLen >= sizeof(tok)) tokLen = sizeof(tok) - 1;
        std::memcpy(tok, tokStart, tokLen);
        tok[tokLen] = 0;

        uint8_t b = 0;
        switch (nameIndex("ch\0id\0cs\0vv\0", tok)) {
            case 0: slot->chIndex = uint8_t(msgLen); break;
            case 1: slot->idIndex = uint8_t(msgLen); break;
            case 2: slot->csIndex = uint8_t(msgLen); break;
            case 3:
                if (slot->vvIndex == kNone) slot->vvIndex = uint8_t(msgLen);
                else if (slot->vvIndex2 == kNone) slot->vvIndex2 = uint8_t(msgLen);
                else continue;   // a third value byte is dropped
                break;
            default:
                if (!parseHexByte(tok, &b)) continue;   // unknown token: dropped (keeps the parser robust)
                break;
        }
        if (msgLen >= kMaxMsg) {
            overflow = true;
            break;
        }
        msg[msgLen++] = b;
    }

    if (overflow) msgLen = 0;
    std::memcpy(slot->msg, msg, kMaxMsg);
    slot->msgLen = uint8_t(msgLen);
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
    kSynthName, kSynthChannelBase, kSynthDeviceId,
};
constexpr char kSynthKeys[] = "name\0channel_base\0device_id\0";
// Keys with a special parser first, then the keys that are plain clamped
// integers (kSlotInts, same order).
constexpr char kSlotKeys[] =
    "label\0group\0type\0options\0options_more\0mode\0checksum\0encoding\0msg\0skip_recall\0signed\0options_from\0"
    "cc\0min\0max\0cs_start\0cs_end\0default\0nrpn_msb\0nrpn_lsb\0nrpn_14bit\0channel\0";

enum SlotKey : uint8_t {
    kSlotLabel, kSlotGroup, kSlotType, kSlotOptions, kSlotOptionsMore, kSlotMode, kSlotChecksum, kSlotEncoding,
    kSlotMsg, kSlotSkipRecall, kSlotSigned, kSlotOptionsFrom, kSlotFirstInt,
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
};

void setBit(uint8_t& flags, uint8_t bit, bool on) {
    flags = on ? uint8_t(flags | bit) : uint8_t(flags & ~bit);
}

void applySynthKey(CcTemplate& out, const char* key, const char* val) {
    switch (nameIndex(kSynthKeys, key)) {
        case kSynthName: copyStr(out.name, sizeof(out.name), val); break;
        case kSynthChannelBase: out.channelBase = uint8_t(parseInt(val, 0, 127) & 1); break;
        case kSynthDeviceId: out.deviceId = int8_t(parseInt(val, -1, 127)); break;
        default: break;
    }
}

void applySlotKey(CcTemplate& out, CcSlot& s, const char* key, const char* val) {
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
        return;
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
                        return;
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
        case kSlotMsg: parseMsgTokens(val, &s); break;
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
    fence();
}

int32_t scaleCcSlotValue(const CcSlot& slot, uint8_t uiValue) {
    const int32_t span = int32_t(slot.max) - int32_t(slot.min);
    const int32_t rounded = (span >= 0) ? 63 : -63;
    return int32_t(slot.min) + (int32_t(uiValue) * span + rounded) / 127;
}

bool parseCcTemplate(const char* text, size_t len, CcTemplate& out) {
    resetCcTemplate(out);

    const char* p = text;
    const char* end = text + len;
    CcSlot* curSlot = nullptr;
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
            } else {
                // Keys of an unusable section header must not leak into the
                // previous slot.
                inSynth = false;
                curSlot = nullptr;
                if (std::strncmp(section, "slot.", 5) == 0) {
                    const char* num = section + 5;
                    if (*num < '0' || *num > '9') continue;
                    const int slotNum = parseInt(num, 0, 1000);
                    if (slotNum >= kCcTemplateMaxSlots) continue;
                    curSlot = &out.slots[slotNum];
                    *curSlot = CcSlot{};
                    curSlot->valid = true;
                    if (uint8_t(slotNum + 1) > out.slotCount) out.slotCount = uint8_t(slotNum + 1);
                }
            }
            continue;
        }

        char *key, *val;
        if (!splitKeyValue(s, &key, &val)) continue;
        if (inSynth) applySynthKey(out, key, val);
        else if (curSlot) applySlotKey(out, *curSlot, key, val);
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
        if (is14Bit) {
            // 14-bit parameter (NRPN/RPN with nrpn_14bit): two data bytes, range 0..16383.
            if (s.min < 0) s.min = 0; else if (s.min > 16383) s.min = 16383;
            if (s.max < 0) s.max = 0; else if (s.max > 16383) s.max = 16383;
        } else if (isSysex && s.encoding == CcEncoding::Bit14) {
            // SysEx with 14bit encoding: two data bytes, range 0..16383.
            if (s.min < 0) s.min = 0; else if (s.min > 16383) s.min = 16383;
            if (s.max < 0) s.max = 0; else if (s.max > 16383) s.max = 16383;
        } else if (isSysex && (s.encoding == CcEncoding::NibLoHi || s.encoding == CcEncoding::NibHiLo)) {
            // SysEx with split-nibble encoding: two 4-bit nibbles, full 8-bit 0x00..0xFF split into two 4-bit nibbles 0x00..0x0F.
            if (s.min < 0) s.min = 0; else if (s.min > 255) s.min = 255;
            if (s.max < 0) s.max = 0; else if (s.max > 255) s.max = 255;
        } else if (s.mode == CcSlotMode::Nrpn) {
            // 7-bit NRPN: a single 7-bit data byte, range 0..127.
            if (s.min < 0) s.min = 0; else if (s.min > 127) s.min = 127;
            if (s.max < 0) s.max = 0; else if (s.max > 127) s.max = 127;
        } else {
            // Default: 7-bit CC, 7-bit SysEx, or any other single-data-byte mode.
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
        int start = s.csStart > 0 ? s.csStart : (out[0] == 0xF0 ? 1 : 0);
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

bool emitCcSlotPackets(const CcTemplate& t, uint8_t slot, uint8_t channel, uint8_t value, CcPacketFn send,
                       void* ctx) {
    if (!t.valid || slot >= t.slotCount) return false;
    const CcSlot& s = t.slots[slot];
    if (!s.valid) return false;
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

        int slot = 0;
        if (std::strcmp(key, "template") == 0) {
            copyStr(out.name, sizeof(out.name), val);   // stem validation is done by the caller
        } else if (presetSlotKey(key, &slot)) {
            out.values[slot] = uint8_t(parseInt(val, 0, 127));
            out.set(slot);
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

void constructCcTemplateStorage() {
    ::new (static_cast<void*>(gCcTemplateStorage)) CcTemplate{};
}

}  // namespace ot
