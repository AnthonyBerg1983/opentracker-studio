(function () {
  "use strict";

  const TEMPLATES = [
    "alpha_juno", "minidexed", "yamaha_dx7", "novation_nova", "mutable_ambika",
    "roland_tr09", "roland_ju06", "roland_tr8", "modal_carbon8", "1010_bitbox_mk2",
    "behringer_model_d", "behringer_td3mo", "drumstat_909", "drumstat_808",
    "korg_volca_kick", "modal_cobalt8", "modal_argon8", "teenage_op1",
    "es_disting", "akai_mpc2500", "akai_s3200xl", "axoloti_core", "empress_zoia",
    "conductive_ndlr", "squarp_hermod"
  ];
  const DEFAULT_TEMPLATE = "alpha_juno";

  let activeTemplate = null;
  let lastZipBlob = null;
  let lastZipName = "";
  let singlePreset = null;

  const $ = (id) => document.getElementById(id);
  const logEl = $("log");
  const statusEl = $("status");
  const dlBtn = $("downloadBtn");

  function setStatus(text, state = "") {
    statusEl.textContent = text;
    statusEl.className = "status-bar " + state;
  }

  function log(msg, level = "info") {
    const line = document.createElement("div");
    line.className = "log-" + level;
    line.textContent = msg;
    logEl.appendChild(line);
    logEl.scrollTop = logEl.scrollHeight;
  }

  function parseCcmap(text, fileName) {
    const stem = fileName.replace(/\.ccmap$/i, "");
    const tmpl = { stem, name: stem, bankFormat: "", dumpHeader: [], dumpLen: 0, slots: [] };
    let section = "";
    let curSlot = null;
    for (const rawLine of text.split(/\r?\n/)) {
      const line = rawLine.trim();
      if (!line || line.startsWith(";") || line.startsWith("#")) continue;
      if (line.startsWith("[") && line.endsWith("]")) {
        section = line.slice(1, -1).trim();
        curSlot = section.startsWith("slot.") ? {
          idx: Number(section.slice(5)),
          min: 0,
          max: 127,
          rxOffset: -1
        } : null;
        if (curSlot && Number.isInteger(curSlot.idx) && curSlot.idx >= 0 && curSlot.idx < 192) {
          tmpl.slots[curSlot.idx] = curSlot;
        } else {
          curSlot = null;
        }
        continue;
      }
      const eq = line.indexOf("=");
      if (eq < 0) continue;
      const key = line.slice(0, eq).trim();
      const value = line.slice(eq + 1).trim();
      if (section === "synth") {
        if (key === "name") tmpl.name = value;
        else if (key === "bank_format") tmpl.bankFormat = value;
        else if (key === "dump_len") tmpl.dumpLen = parseInt(value, 10) || 0;
        else if (key === "dump_header") {
          tmpl.dumpHeader = value.split(/\s+/).map((h) => parseInt(h, 16)).filter((n) => !Number.isNaN(n));
        }
      } else if (curSlot) {
        if (key === "min") curSlot.min = parseInt(value, 10) || 0;
        else if (key === "max") curSlot.max = parseInt(value, 10) || 127;
        else if (key === "rx_offset") curSlot.rxOffset = parseInt(value, 10);
        else if (key === "msg" && stem.toLowerCase() === "yamaha_dx7") {
          const match = /^F0 43 10 ([0-9a-f]{2}) ([0-7][0-9a-f]) vv F7$/i.exec(value);
          if (match) curSlot.dxOffset = 6 + parseInt(match[1], 16) * 128 + parseInt(match[2], 16);
        }
      }
    }
    for (const slot of tmpl.slots) {
      if (slot && slot.rxOffset < 0 && slot.dxOffset >= 6 && slot.dxOffset < 151)
        slot.rxOffset = slot.dxOffset;
    }
    return tmpl;
  }

  function unscaleSlot(slot, rawVal) {
    const span = slot.max - slot.min;
    if (span === 0) return 0;
    const num = (rawVal - slot.min) * 127;
    const absHalf = Math.floor(Math.abs(span) / 2);
    return Math.max(0, Math.min(127, Math.trunc((num >= 0 ? num + absHalf : num - absHalf) / span)));
  }

  function formatCcpre(tmpl, patch, includeProgram) {
    const lines = ["[preset]", `template=${tmpl.stem}`];
    if (includeProgram && Number.isInteger(patch.program) && patch.program >= 0 && patch.program <= 127) {
      lines.push(`program=${patch.program}`);
    }
    for (let i = 0; i < tmpl.slots.length; i++) {
      const slot = tmpl.slots[i];
      if (!slot || slot.rxOffset < 0) continue;
      const rel = slot.rxOffset - patch.baseOffset;
      if (rel < 0 || rel >= patch.rawBytes.length) continue;
      lines.push(`v${i}=${unscaleSlot(slot, patch.rawBytes[rel])}`);
    }
    return lines.join("\n") + "\n";
  }

  function sanitizeStem(name, usedSet, fallback = "Preset") {
    let base = name.replace(/[^A-Za-z0-9 _-]/g, "_").trim().slice(0, 17).replace(/[_ ]+$/, "");
    if (!base) base = fallback;
    let candidate = base;
    let n = 2;
    while (usedSet.has(candidate.toLowerCase())) {
      const suffix = `_${n++}`;
      candidate = base.slice(0, 17 - suffix.length) + suffix;
    }
    usedSet.add(candidate.toLowerCase());
    return candidate;
  }

  const CRC_TABLE = (() => {
    const table = new Uint32Array(256);
    for (let i = 0; i < 256; i++) {
      let c = i;
      for (let k = 0; k < 8; k++) c = c & 1 ? 0xedb88320 ^ (c >>> 1) : c >>> 1;
      table[i] = c >>> 0;
    }
    return table;
  })();

  function crc32(data) {
    let crc = 0xffffffff;
    for (let i = 0; i < data.length; i++) crc = CRC_TABLE[(crc ^ data[i]) & 0xff] ^ (crc >>> 8);
    return (crc ^ 0xffffffff) >>> 0;
  }

  function buildZip(entries) {
    const encoder = new TextEncoder();
    const parts = [];
    const central = [];
    let offset = 0;
    for (const entry of entries) {
      const nameBytes = encoder.encode(entry.path);
      const dataBytes = encoder.encode(entry.content);
      const crc = crc32(dataBytes);
      const local = new Uint8Array(30 + nameBytes.length);
      const lv = new DataView(local.buffer);
      lv.setUint32(0, 0x04034b50, true);
      lv.setUint16(4, 20, true);
      lv.setUint32(14, crc, true);
      lv.setUint32(18, dataBytes.length, true);
      lv.setUint32(22, dataBytes.length, true);
      lv.setUint16(26, nameBytes.length, true);
      local.set(nameBytes, 30);
      const cd = new Uint8Array(46 + nameBytes.length);
      const cv = new DataView(cd.buffer);
      cv.setUint32(0, 0x02014b50, true);
      cv.setUint16(4, 20, true);
      cv.setUint16(6, 20, true);
      cv.setUint32(16, crc, true);
      cv.setUint32(20, dataBytes.length, true);
      cv.setUint32(24, dataBytes.length, true);
      cv.setUint16(28, nameBytes.length, true);
      cv.setUint32(42, offset, true);
      cd.set(nameBytes, 46);
      parts.push(local, dataBytes);
      central.push(cd);
      offset += local.length + dataBytes.length;
    }
    const cdSize = central.reduce((sum, bytes) => sum + bytes.length, 0);
    const eocd = new Uint8Array(22);
    const ev = new DataView(eocd.buffer);
    ev.setUint32(0, 0x06054b50, true);
    ev.setUint16(8, entries.length, true);
    ev.setUint16(10, entries.length, true);
    ev.setUint32(12, cdSize, true);
    ev.setUint32(16, offset, true);
    return new Blob([...parts, ...central, eocd], { type: "application/zip" });
  }

  async function selectBuiltinTemplate(stem) {
    if (!TEMPLATES.includes(stem)) {
      activeTemplate = null;
      dlBtn.disabled = true;
      setStatus("The selected .ccmap template is not available.", "err");
      log(`Error: Unknown template selection "${stem}".`, "err");
      return;
    }

    setStatus(`Loading ${stem}.ccmap...`);
    const templateUrls = [
      new URL(`./templates/${encodeURIComponent(stem)}.ccmap`, document.baseURI),
      new URL(`../../Patches/MIDI/${encodeURIComponent(stem)}.ccmap`, document.baseURI),
    ];
    const errors = [];
    for (const templateUrl of templateUrls) {
      try {
        const response = await fetch(templateUrl);
        if (!response.ok) {
          errors.push(`${templateUrl.pathname}: HTTP ${response.status} ${response.statusText}`);
          continue;
        }
        activeTemplate = parseCcmap(await response.text(), `${stem}.ccmap`);
        setStatus(`Ready - Template: ${activeTemplate.stem} (${activeTemplate.slots.filter(Boolean).length} slots)`, "ok");
        log(`Loaded template: ${templateUrl.pathname}`, "ok");
        return;
      } catch (error) {
        errors.push(`${templateUrl.pathname}: ${error.message}`);
      }
    }
    activeTemplate = null;
    dlBtn.disabled = true;
    setStatus("Could not load the repository .ccmap. Serve the repository over HTTP or drop a custom .ccmap.", "err");
    log(`Template unavailable: ${errors.join("; ")}`, "err");
  }

  async function handleFiles(fileList) {
    const files = Array.from(fileList);
    if (!files.length) return;
    const ccmapFile = files.find((file) => file.name.toLowerCase().endsWith(".ccmap"));
    if (ccmapFile) {
      activeTemplate = parseCcmap(await ccmapFile.text(), ccmapFile.name);
      setStatus(`Ready - Custom template: ${activeTemplate.stem}`, "ok");
      log(`Loaded custom template: ${ccmapFile.name}`, "ok");
    }
    const syxFiles = files.filter((file) => file.name.toLowerCase().endsWith(".syx"));
    if (!syxFiles.length) return;
    if (!activeTemplate) {
      setStatus("Select or drop a .ccmap template first.", "err");
      log("Error: No .ccmap template loaded.", "err");
      return;
    }
    if (!activeTemplate.slots.some((slot) => slot && slot.rxOffset >= 0)) {
      dlBtn.disabled = true;
      lastZipBlob = null;
      singlePreset = null;
      setStatus("The selected template has no supported SysEx parameter mappings.", "err");
      log("No mapped parameters: this template cannot convert SysEx dumps.", "err");
      return;
    }
    dlBtn.disabled = true;
    lastZipBlob = null;
    singlePreset = null;
    const includeProgram = $("includeProg").checked;
    const usedRootStems = new Set();
    const usedBankFolders = new Set();
    const entries = [];
    let validFiles = 0;
    setStatus(`Converting ${syxFiles.length} file(s)...`);
    for (const file of syxFiles) {
      const data = new Uint8Array(await file.arrayBuffer());
      const result = window.OT_PRESET_SCHEMAS.decodeByTemplate(activeTemplate, data, file.name);
      if (result.skipInfo) {
        log(`INFO ${file.name}: ${result.skipInfo}`, "warn");
        continue;
      }
      if (result.error) {
        log(`SKIP ${file.name}: ${result.error}`, "err");
        continue;
      }
      validFiles++;
      const warning = result.warning ? ` (${result.warning})` : "";
      const logLevel = result.warning ? "warn" : "ok";
      if (result.patches.length > 1) {
        const rawBankName = file.name.replace(/\.[^.]+$/, "");
        const bankFolder = sanitizeStem(rawBankName, usedBankFolders, "Bank");
        const usedPatchStems = new Set();
        for (const patch of result.patches) {
          const patchStem = sanitizeStem(patch.name, usedPatchStems);
          entries.push({
            fileName: `${patchStem}.ccpre`,
            path: `Patches/MIDI/${activeTemplate.stem}/${bankFolder}/${patchStem}.ccpre`,
            content: formatCcpre(activeTemplate, patch, includeProgram),
          });
        }
        log(`OK   ${file.name} -> [${bankFolder}]/ (${result.patches.length} presets)${warning}`, logLevel);
      } else {
        const patch = result.patches[0];
        const patchStem = sanitizeStem(patch.name, usedRootStems);
        entries.push({
          fileName: `${patchStem}.ccpre`,
          path: `Patches/MIDI/${activeTemplate.stem}/${patchStem}.ccpre`,
          content: formatCcpre(activeTemplate, patch, includeProgram),
        });
        log(`OK   ${file.name} -> ${patchStem}.ccpre${warning}`, logLevel);
      }
    }
    if (!entries.length) {
      setStatus("Conversion finished - 0 valid presets found.", "err");
      return;
    }
    if (entries.length === 1) {
      singlePreset = entries[0];
      dlBtn.textContent = `Download ${singlePreset.fileName}`;
    } else {
      lastZipBlob = buildZip(entries);
      lastZipName = `${activeTemplate.stem}_presets.zip`;
      dlBtn.textContent = `Download ${lastZipName} (${entries.length} presets)`;
    }
    dlBtn.disabled = false;
    setStatus(`Converted ${entries.length} preset(s) from ${validFiles}/${syxFiles.length} file(s).`, "ok");
  }

  dlBtn.addEventListener("click", () => {
    const blob = singlePreset ? new Blob([singlePreset.content], { type: "text/plain" }) : lastZipBlob;
    const name = singlePreset ? singlePreset.fileName : lastZipName;
    if (!blob) return;
    const link = document.createElement("a");
    link.href = URL.createObjectURL(blob);
    link.download = name;
    link.click();
    URL.revokeObjectURL(link.href);
  });
  $("clearLogBtn").addEventListener("click", () => {
    logEl.innerHTML = "";
    setStatus(activeTemplate ? `Ready - Template: ${activeTemplate.stem}` : "Idle");
  });

  const templateSelect = $("templateSelect");
  for (const stem of TEMPLATES) {
    const option = document.createElement("option");
    option.value = stem;
    option.textContent = stem;
    templateSelect.appendChild(option);
  }
  templateSelect.value = DEFAULT_TEMPLATE;
  templateSelect.addEventListener("change", () => selectBuiltinTemplate(templateSelect.value));

  const dropZone = $("dropZone");
  const fileInput = $("fileInput");
  dropZone.addEventListener("click", () => fileInput.click());
  dropZone.addEventListener("keydown", (event) => {
    if (event.key === "Enter" || event.key === " ") {
      event.preventDefault();
      fileInput.click();
    }
  });
  fileInput.addEventListener("change", () => {
    handleFiles(fileInput.files);
    fileInput.value = "";
  });
  dropZone.addEventListener("dragover", (event) => {
    event.preventDefault();
    dropZone.classList.add("dragover");
  });
  dropZone.addEventListener("dragleave", () => dropZone.classList.remove("dragover"));
  dropZone.addEventListener("drop", (event) => {
    event.preventDefault();
    dropZone.classList.remove("dragover");
    handleFiles(event.dataTransfer.files);
  });
  selectBuiltinTemplate(DEFAULT_TEMPLATE);
})();
