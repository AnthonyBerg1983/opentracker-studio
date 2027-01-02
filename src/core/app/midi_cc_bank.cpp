#include "app/midi_cc_template.h"

#include <cstdio>
#include <cstring>

namespace ot {
namespace {

bool alphaTrailingHeader(const uint8_t* data, size_t len) {
    return len == 4 && data[0] == 0xF0 && data[1] == 0x41 &&
           data[2] == 0x37 && data[3] <= 15;
}

// [I] JU-2 MIDI implementation 3.3: sixteen numbered BLD packets.
bool alphaTone(const uint8_t* data, size_t len, int selected, uint8_t* tone) {
    constexpr size_t packetLen = 266;
    if (len < 16 * packetLen) return false;
    uint16_t seen = 0;
    for (size_t pos = 0; pos < len;) {
        if (data[pos] != 0xF0) { ++pos; continue; }
        // [I] Some bank files end with a stray, incomplete BLD header.
        if (seen == 0xFFFF && alphaTrailingHeader(data + pos, len - pos)) break;
        size_t end = pos + 1;
        while (end < len && data[end] < 0x80) ++end;
        if (end == len || data[end] != 0xF7) return false;
        const uint8_t* p = data + pos;
        const size_t size = end - pos + 1;
        if (size >= 7 && p[1] == 0x41 && p[2] == 0x37 && p[3] <= 15 &&
            p[4] == 0x23 && (p[5] == 0x30 || p[5] == 0x40)) {
            pos = end + 1;
            continue;
        }
        if (size != packetLen || p[1] != 0x41 || p[2] != 0x37 || p[3] > 15 ||
            p[4] != 0x23 || p[5] != 0x20 || p[6] != 1 || p[7] != 0 ||
            p[8] > 60 || (p[8] & 3)) return false;
        const uint16_t bit = uint16_t(1u << (p[8] / 4));
        if (seen & bit) return false;
        seen |= bit;
        for (int i = 9; i < 265; ++i)
            if (p[i] > 15) return false;
        if (tone && selected >= p[8] && selected < p[8] + 4) {
            const uint8_t* n = p + 9 + (selected - p[8]) * 64;
            for (int i = 0; i < 32; ++i) tone[i] = uint8_t(n[2 * i] | (n[2 * i + 1] << 4));
        }
        pos = end + 1;
    }
    return seen == 0xFFFF;
}

bool dxBank(const uint8_t* d, size_t len) {
    if (len != 4104 || d[0] != 0xF0 || d[1] != 0x43 || d[2] > 15 ||
        d[3] != 9 || d[4] != 0x20 || d[5] != 0 || d[4103] != 0xF7) return false;
    unsigned sum = 0;
    for (size_t i = 6; i <= 4102; ++i) {
        if (d[i] > 127) return false;
        sum += d[i];
    }
    return (sum & 127) == 0;
}

void patchName(char* out, size_t cap, const uint8_t* data, bool alpha, int index) {
    if (!cap) return;
    static constexpr char alphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789 -";
    size_t n = 0;
    while (n < 10 && n + 1 < cap) {
        const uint8_t b = data[n];
        out[n++] = alpha ? alphabet[b & 63] : (b >= 32 && b <= 126 ? char(b) : ' ');
    }
    while (n && out[n - 1] == ' ') --n;
    size_t lead = 0;
    while (lead < n && out[lead] == ' ') ++lead;
    if (lead) { std::memmove(out, out + lead, n - lead); n -= lead; }
    out[n] = 0;
    if (!n) std::snprintf(out, cap, "Patch %02d", index + 1);
}

unsigned alphaBits(const uint8_t* t, int first, int count) {
    unsigned value = 0;
    for (int i = 0; i < count; ++i) value = (value << 1) | (t[4 + first + i] >> 7);
    return value;
}

void alphaApr(const uint8_t* t, uint8_t* a) {
    a[0] = alphaBits(t, 1, 2); a[1] = alphaBits(t, 3, 2);
    a[2] = alphaBits(t, 5, 2); a[3] = alphaBits(t, 13, 2);
    a[4] = alphaBits(t, 10, 3); a[5] = alphaBits(t, 7, 3);
    a[6] = alphaBits(t, 17, 2); a[7] = alphaBits(t, 19, 2);
    a[8] = alphaBits(t, 21, 2); a[9] = alphaBits(t, 15, 2);
    a[10] = alphaBits(t, 0, 1);
    a[11] = t[3] & 127; a[12] = t[4] & 127; a[13] = t[0] >> 4;
    a[14] = t[5] & 127; a[15] = t[6] & 127;
    a[16] = t[7] & 127; a[17] = t[8] & 127;
    a[18] = t[10] & 127; a[19] = t[9] & 127;
    a[20] = t[0] & 15; a[21] = t[1] >> 4;
    a[22] = t[11] & 127; a[23] = t[1] & 15;
    for (int i = 24; i <= 32; ++i) a[i] = t[i - 12] & 127;
    a[33] = t[2] >> 4;
    a[34] = uint8_t(((t[27] >> 6) | ((t[28] >> 6) << 2) |
                     ((t[29] >> 6) << 4) | ((t[30] >> 6) << 6)) & 127);
    a[35] = t[2] & 15;
}

void dxVced(const uint8_t* v, uint8_t* out) {
    for (int i = 0; i < 6; ++i) {
        const uint8_t* s = v + i * 17;
        uint8_t* d = out + i * 21;
        std::memcpy(d, s, 11);
        d[11] = s[11] & 3; d[12] = (s[11] >> 2) & 3;
        d[13] = s[12] & 7; d[14] = s[13] & 3;
        d[15] = (s[13] >> 2) & 7; d[16] = s[14];
        d[17] = s[15] & 1; d[18] = (s[15] >> 1) & 31;
        d[19] = s[16]; d[20] = (s[12] >> 3) & 15;
    }
    std::memcpy(out + 126, v + 102, 8);
    out[134] = v[110] & 31; out[135] = v[111] & 7;
    out[136] = (v[111] >> 3) & 1;
    std::memcpy(out + 137, v + 112, 4);
    out[141] = v[116] & 1; out[142] = (v[116] >> 1) & 7;
    out[143] = (v[116] >> 4) & 7; out[144] = v[117];
    std::memcpy(out + 145, v + 118, 10);
}

bool validVoice(const uint8_t* v, bool alpha) {
    if (alpha)
        return v[4] <= 5 && v[5] <= 5 && v[35] <= 12;
    for (int op = 0; op < 6; ++op) {
        const uint8_t* p = v + op * 21;
        for (int i = 0; i <= 10; ++i) if (p[i] > 99) return false;
        if (p[16] > 99 || p[19] > 99 || p[20] > 14) return false;
    }
    for (int i = 126; i <= 133; ++i) if (v[i] > 99) return false;
    for (int i = 137; i <= 140; ++i) if (v[i] > 99) return false;
    return v[142] <= 5 && v[144] <= 48;
}

bool decodeVoice(const CcTemplate& t, const uint8_t* data, size_t len, int patch, uint8_t* decoded) {
    if (!t.valid || !data || patch < 0) return false;
    if (t.flags.bankFormat == uint8_t(CcBankFormat::AlphaJunoBld)) {
        uint8_t tone[32];
        if (patch >= 64 || !alphaTone(data, len, patch, tone)) return false;
        alphaApr(tone, decoded);
        return validVoice(decoded, true);
    }
    if (t.flags.bankFormat != uint8_t(CcBankFormat::Dx7Vmem) ||
        patch >= 32 || !dxBank(data, len)) return false;
    dxVced(data + 6 + patch * 128, decoded);
    return validVoice(decoded, false);
}
}  // namespace

int indexCcSysExBank(const CcTemplate& t, const uint8_t* data, size_t len,
                     char* names, size_t stride, int maxNames) {
    if (!t.valid || !data) return 0;
    const bool alpha = t.flags.bankFormat == uint8_t(CcBankFormat::AlphaJunoBld);
    if (alpha ? !alphaTone(data, len, -1, nullptr) :
        t.flags.bankFormat != uint8_t(CcBankFormat::Dx7Vmem) || !dxBank(data, len)) return 0;
    const int count = alpha ? 64 : 32;
    if (names && stride && maxNames > 0) {
        if (alpha) {
            for (size_t pos = 0; pos < len;) {
                if (data[pos] != 0xF0) { ++pos; continue; }
                if (alphaTrailingHeader(data + pos, len - pos)) break;
                size_t end = pos + 1;
                while (data[end] != 0xF7) ++end;
                if (data[pos + 5] == 0x20) {
                    for (int p = 0; p < 4; ++p) {
                        const int i = data[pos + 8] + p;
                        if (i >= maxNames) continue;
                        const uint8_t* n = data + pos + 9 + p * 64 + 42;
                        uint8_t name[10];
                        for (int j = 0; j < 10; ++j)
                            name[j] = uint8_t(n[2 * j] | (n[2 * j + 1] << 4));
                        patchName(names + size_t(i) * stride, stride, name, true, i);
                    }
                }
                pos = end + 1;
            }
        } else {
            for (int i = 0; i < count && i < maxNames; ++i)
                patchName(names + size_t(i) * stride, stride,
                          data + 6 + i * 128 + 118, false, i);
        }
    }
    return count;
}

size_t compactCcSysExBank(const CcTemplate& t, const uint8_t* data, size_t len,
                          uint8_t* out, size_t cap) {
    if (!out || !t.valid || !data) return 0;
    if (t.flags.bankFormat == uint8_t(CcBankFormat::Dx7Vmem)) {
        if (cap < 4104 || !dxBank(data, len)) return 0;
        std::memcpy(out, data, 4104);
        return 4104;
    }
    if (t.flags.bankFormat != uint8_t(CcBankFormat::AlphaJunoBld) ||
        cap < 16 * 266 || !alphaTone(data, len, -1, nullptr)) return 0;
    size_t used = 0;
    for (size_t pos = 0; pos < len;) {
        if (data[pos] != 0xF0) { ++pos; continue; }
        if (alphaTrailingHeader(data + pos, len - pos)) break;
        size_t end = pos + 1;
        while (data[end] != 0xF7) ++end;
        if (data[pos + 5] == 0x20) {
            std::memcpy(out + used, data + pos, 266);
            used += 266;
        }
        pos = end + 1;
    }
    return used;
}

bool applyCcSysExBankPatch(CcTemplate& t, const uint8_t* data, size_t len, int patch) {
    const bool alpha = t.flags.bankFormat == uint8_t(CcBankFormat::AlphaJunoBld);
    uint8_t decoded[155];
    if (!decodeVoice(t, data, len, patch, decoded)) return false;
    const int base = alpha ? 7 : 6;
    const int limit = alpha ? 36 : 145;
    bool matched = false;
    for (int i = 0; i < t.slotCount; ++i) {
        const CcSlot& slot = t.slots[i];
        const int offset = slot.rxOffset - base;
        if (!slot.valid || offset < 0 || offset >= limit) continue;
        t.values[i] = unscaleCcSlotValue(slot, decoded[offset]);
        matched = true;
    }
    return matched;
}

uint8_t buildCcBankBulkMessage(const CcTemplate& t, const uint8_t* data, size_t len,
                               int patch, uint8_t channel, uint8_t* out, size_t cap) {
    const bool alpha = t.flags.bankFormat == uint8_t(CcBankFormat::AlphaJunoBld);
    const int count = alpha ? 36 : 145;
    const int base = alpha ? 7 : 6;
    const int packetLen = alpha ? 44 : 163;
    if (!out || cap < size_t(packetLen) || channel >= 16 || t.channelBase != 0) return 0;
    uint8_t decoded[155];
    if (!decodeVoice(t, data, len, patch, decoded)) return 0;
    uint8_t seen[19] = {};
    for (int i = 0; i < t.slotCount; ++i) {
        const CcSlot& s = t.slots[i];
        const int offset = s.rxOffset - base;
        if (!s.valid || offset < 0 || offset >= count) continue;
        if ((s.flags & 1) || (s.channel && s.channel != channel + 1) ||
            s.mode != CcSlotMode::SysEx || s.encoding != CcEncoding::Bit7 ||
            s.rxEncoding != CcEncoding::Bit7 ||
            scaleCcSlotValue(s, unscaleCcSlotValue(s, decoded[offset])) != decoded[offset])
            return 0;
        const bool sameParameter = alpha
            ? s.msgLen == 10 && s.msg[0] == 0xF0 && s.msg[1] == 0x41 &&
              s.msg[2] == 0x36 && (s.chIndex == 3 || (s.chIndex == 0xFF && s.msg[3] == channel)) &&
              s.msg[4] == 0x23 && s.msg[5] == 0x20 && s.msg[6] == 1 &&
              s.msg[7] == offset && s.vvIndex == 8 && s.msg[9] == 0xF7
            : s.msgLen == 7 && s.msg[0] == 0xF0 && s.msg[1] == 0x43 &&
              s.chIndex == 0xFF && s.msg[2] == (0x10 | channel) &&
              s.msg[3] == (offset >> 7) && s.msg[4] == (offset & 127) &&
              s.vvIndex == 5 && s.msg[6] == 0xF7;
        if (!sameParameter || s.checksum != CcChecksum::kNone) return 0;
        seen[offset / 8] |= uint8_t(1u << (offset % 8));
    }
    for (int i = 0; i < count; ++i)
        if (!(seen[i / 8] & (1u << (i % 8)))) return 0;
    if (alpha) {
        const uint8_t header[] = {0xF0, 0x41, 0x35, channel, 0x23, 0x20, 1};
        std::memcpy(out, header, sizeof(header));
        std::memcpy(out + 7, decoded, 36);
    } else {
        const uint8_t header[] = {0xF0, 0x43, channel, 0, 1, 0x1B};
        std::memcpy(out, header, sizeof(header));
        std::memcpy(out + 6, decoded, 155);
        unsigned sum = 0;
        for (int i = 6; i < 161; ++i) sum += out[i];
        out[161] = uint8_t((0u - sum) & 127);
    }
    out[packetLen - 1] = 0xF7;
    return uint8_t(packetLen);
}
}  // namespace ot
