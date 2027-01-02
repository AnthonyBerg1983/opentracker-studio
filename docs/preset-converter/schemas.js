(function () {
  "use strict";

  function alphabetFromIndex(index) {
    const alphabet = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789 -";
    return alphabet[index] || "";
  }

  function alphaJunoName(bytes) {
    let name = "";
    for (let i = 0; i < bytes.length; i++) name += alphabetFromIndex(bytes[i] & 63);
    return name.trim();
  }

  function alphaBits(t, first, count) {
    let value = 0;
    for (let i = 0; i < count; i++) value = (value << 1) | (t[4 + first + i] >> 7);
    return value;
  }

  function alphaApr(t) {
    const a = new Uint8Array(36);
    a[0] = alphaBits(t, 1, 2); a[1] = alphaBits(t, 3, 2);
    a[2] = alphaBits(t, 5, 2); a[3] = alphaBits(t, 13, 2);
    a[4] = Math.min(5, alphaBits(t, 10, 3));
    a[5] = Math.min(5, alphaBits(t, 7, 3));
    a[6] = alphaBits(t, 17, 2); a[7] = alphaBits(t, 19, 2);
    a[8] = alphaBits(t, 21, 2); a[9] = alphaBits(t, 15, 2);
    a[10] = t[4] & 128 ? 1 : 0;
    a[11] = t[3] & 127; a[12] = t[4] & 127; a[13] = t[0] >> 4;
    a[14] = t[5] & 127; a[15] = t[6] & 127;
    a[16] = t[7] & 127; a[17] = t[8] & 127;
    a[18] = t[10] & 127; a[19] = t[9] & 127;
    a[20] = t[0] & 15; a[21] = t[1] >> 4;
    a[22] = t[11] & 127; a[23] = t[1] & 15;
    for (let i = 24; i <= 32; i++) a[i] = t[i - 12] & 127;
    a[33] = t[2] >> 4;
    a[34] = ((t[27] >> 6) | ((t[28] >> 6) << 2) |
             ((t[29] >> 6) << 4) | ((t[30] >> 6) << 6)) & 127;
    a[35] = Math.min(12, t[2] & 15);
    return a;
  }

  function dxVced(v) {
    const out = new Uint8Array(155);
    for (let i = 0; i < 6; i++) {
      const s = v.subarray(i * 17, i * 17 + 17);
      const d = i * 21;
      out.set(s.subarray(0, 11), d);
      out[d + 11] = s[11] & 3; out[d + 12] = (s[11] >> 2) & 3;
      out[d + 13] = s[12] & 7; out[d + 14] = s[13] & 3;
      out[d + 15] = (s[13] >> 2) & 7; out[d + 16] = s[14];
      out[d + 17] = s[15] & 1; out[d + 18] = (s[15] >> 1) & 31;
      out[d + 19] = s[16]; out[d + 20] = (s[12] >> 3) & 15;
    }
    out.set(v.subarray(102, 110), 126);
    out[134] = v[110] & 31; out[135] = v[111] & 7;
    out[136] = (v[111] >> 3) & 1;
    out.set(v.subarray(112, 116), 137);
    out[141] = v[116] & 1; out[142] = (v[116] >> 1) & 7;
    out[143] = (v[116] >> 4) & 7; out[144] = v[117];
    out.set(v.subarray(118, 128), 145);
    return out;
  }

  function splitSysex(data) {
    const packets = [];
    for (let pos = 0; pos < data.length;) {
      if (data[pos] !== 0xf0) { pos++; continue; }
      let end = pos + 1;
      while (end < data.length && data[end] < 0x80) end++;
      if (end >= data.length || data[end] !== 0xf7) return packets;
      packets.push(data.subarray(pos, end + 1));
      pos = end + 1;
    }
    return packets;
  }

  function decodeAlphaBank(data, fileName) {
    if (data.length === 54 && data[0] === 0xf0 && data[1] === 0x41 &&
        data[2] === 0x35 && data[4] === 0x23 && data[5] === 0x20 &&
        data[6] === 0x01 && data[53] === 0xf7) {
      const name = alphaJunoName(data.subarray(43, 53));
      return {
        patches: [{
          name: name || fileName.replace(/\.syx$/i, ""),
          program: null,
          baseOffset: 7,
          rawBytes: data.slice(7, 43),
        }],
      };
    }
    if (data.length < 16 * 266) return { error: "Incomplete Alpha Juno 64-tone bank" };
    const seen = new Set();
    const tones = new Map();
    const names = new Map();
    let skippedOtherDump = false;
    let repairedNibbles = 0;
    let clampedEnums = 0;
    let pos = 0;
    while (pos < data.length) {
      if (data[pos] !== 0xf0) { pos++; continue; }
      if (data.length - pos === 4 && data[pos + 1] === 0x41 &&
          data[pos + 2] === 0x37 && data[pos + 3] <= 15) break;
      let end = pos + 1;
      while (end < data.length && data[end] < 0x80) end++;
      if (end >= data.length || data[end] !== 0xf7) return { error: "Malformed Alpha Juno SysEx packet" };
      const p = data.subarray(pos, end + 1);
      if (p.length >= 7 && p[1] === 0x41 && (p[2] === 0x35 || p[2] === 0x37) && p[3] <= 15 &&
          p[4] === 0x23 && (p[5] === 0x30 || p[5] === 0x40)) {
        skippedOtherDump = true;
        pos = end + 1;
        continue;
      }
      if (p.length === 266 && p[1] === 0x41 && p[2] === 0x37 && p[3] <= 15 &&
          p[4] === 0x23 && p[5] === 0x20 && p[6] === 1 && p[7] === 0 &&
          p[8] <= 60 && (p[8] & 3) === 0) {
        if (seen.has(p[8])) return { error: "Duplicate Alpha Juno bank record" };
        seen.add(p[8]);
        for (let i = 9; i < 265; i++) {
          if (p[i] > 15) repairedNibbles++;
        }
        for (let j = 0; j < 4; j++) {
          const tone = new Uint8Array(32);
          const n = p.subarray(9 + j * 64);
          for (let i = 0; i < 32; i++) tone[i] = (n[2 * i] & 15) | ((n[2 * i + 1] & 15) << 4);
          const index = p[8] + j;
          tones.set(index, tone);
          let name = "";
          const nameData = p.subarray(9 + j * 64 + 42);
          for (let i = 0; i < 10; i++) {
            const b = nameData[2 * i] | (nameData[2 * i + 1] << 4);
            name += alphabetFromIndex(b & 63);
          }
          names.set(index, name.trim());
        }
      } else if (seen.size !== 16) {
        if (!(p.length === 4 && p[1] === 0x41 && p[2] === 0x37 && p[3] <= 15)) {
          return { error: "Invalid Alpha Juno BLD packet" };
        }
      }
      pos = end + 1;
    }
    if (seen.size !== 16) {
      if (seen.size === 0 && skippedOtherDump) {
        return { skipInfo: "MKS-50 Patch/Chord metadata (contains tone pointers, no synth parameters)" };
      }
      return { error: "Alpha Juno bank does not contain all 64 tones" };
    }
    const patches = [];
    for (let i = 0; i < 64; i++) {
      const raw = alphaApr(tones.get(i));
      const tone = tones.get(i);
      if (alphaBits(tone, 10, 3) > 5) clampedEnums++;
      if (alphaBits(tone, 7, 3) > 5) clampedEnums++;
      if ((tone[2] & 15) > 12) clampedEnums++;
      const name = names.get(i) || "";
      patches.push({ name: name || `Patch ${String(i + 1).padStart(2, "0")}`, program: i, baseOffset: 7, rawBytes: raw });
    }
    const warning = [];
    if (repairedNibbles) warning.push(`repaired ${repairedNibbles} out-of-range nibble(s)`);
    if (clampedEnums) warning.push(`clamped ${clampedEnums} enum value(s)`);
    return { patches, warning: warning.join(", ") };
  }

  function dxName(data, index) {
    let name = "";
    for (let i = 0; i < 10; i++) {
      const b = data[i];
      name += b >= 32 && b <= 126 ? String.fromCharCode(b) : " ";
    }
    name = name.trim();
    return name || `Patch ${String(index + 1).padStart(2, "0")}`;
  }

  function decodeDxBank(data) {
    if (data.length !== 4104 || data[0] !== 0xf0 || data[1] !== 0x43 ||
        data[2] > 15 || data[3] !== 9 || data[4] !== 0x20 || data[5] !== 0 ||
        data[4103] !== 0xf7) return { error: "Invalid Yamaha DX7 VMEM bank" };
    let sum = 0;
    for (let i = 6; i <= 4102; i++) {
      if (data[i] > 127) return { error: "Invalid Yamaha DX7 VMEM data" };
      sum += data[i];
    }
    if ((sum & 127) !== 0) return { error: "Yamaha DX7 VMEM checksum failed" };
    const patches = [];
    for (let i = 0; i < 32; i++) {
      const record = data.subarray(6 + i * 128, 6 + (i + 1) * 128);
      const raw = dxVced(record);
      patches.push({ name: dxName(record.subarray(118, 128), i), program: i, baseOffset: 6, rawBytes: raw });
    }
    return { patches };
  }

  function decodeDxSingle(data, fileName) {
    if (data.length !== 163 || data[0] !== 0xf0 || data[1] !== 0x43 ||
        data[2] > 15 || data[3] !== 0 || data[4] !== 1 || data[5] !== 0x1b ||
        data[162] !== 0xf7) return { error: "Invalid Yamaha DX7 VCED patch" };
    let sum = 0;
    for (let i = 6; i <= 161; i++) {
      if (data[i] > 127) return { error: "Invalid Yamaha DX7 VCED data" };
      sum += data[i];
    }
    if ((sum & 127) !== 0) return { error: "Yamaha DX7 VCED checksum failed" };
    const name = dxName(data.subarray(151, 161), 0);
    return { patches: [{ name: name === "Patch 01" ? fileName.replace(/\.syx$/i, "") : name,
                         program: null, baseOffset: 6, rawBytes: data.slice(6, 161) }] };
  }

  function decodeGeneric(tmpl, data, fileName) {
    const packets = splitSysex(data);
    if (!packets.length) return { error: "No valid SysEx packet found" };
    const patches = [];
    for (let i = 0; i < packets.length; i++) {
      const p = packets[i];
      const header = tmpl.dumpHeader || [];
      const matchesHeader = header.length === 0 || header.every((b, j) => p[j] === b);
      if (!matchesHeader || (tmpl.dumpLen && p.length !== tmpl.dumpLen)) continue;
      let name = fileName.replace(/\.syx$/i, "").trim();
      if (packets.length > 1) name += ` ${i + 1}`;
      patches.push({
        name,
        program: i < 128 ? i : null,
        baseOffset: 0,
        rawBytes: p,
      });
    }
    if (!patches.length) {
      return { error: "SysEx packet does not match the selected template dump header" };
    }
    return { patches };
  }

  window.OT_PRESET_SCHEMAS = {
    decodeByTemplate(tmpl, data, fileName) {
      const stem = tmpl.stem.toLowerCase();
      if (tmpl.bankFormat === "alpha_juno_bld" || stem === "alpha_juno") {
        if (data.length >= 16 * 266 || data.length === 54) return decodeAlphaBank(data, fileName);
        const packets = splitSysex(data);
        if (packets.some((packet) =>
          packet.length >= 7 && packet[1] === 0x41 && packet[2] === 0x37 &&
          packet[4] === 0x23 && packet[5] === 0x40
        )) {
          return { skipInfo: "MKS-50 Patch/Chord metadata (contains tone pointers, no synth parameters)" };
        }
      }
      if (tmpl.bankFormat === "dx7_vmem" || stem === "minidexed" || stem === "yamaha_dx7") {
        if (data.length === 4104) return decodeDxBank(data);
        if (data.length === 163) return decodeDxSingle(data, fileName);
        return { error: "Expected a Yamaha DX7 VCED patch or VMEM bank" };
      }
      return decodeGeneric(tmpl, data, fileName);
    }
  };
})();
