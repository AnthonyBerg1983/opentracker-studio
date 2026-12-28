# Changelog

All notable changes to **OpenTracker Studio** are documented in this file.

## - 2026-12-27

### Per-Track Polymetric & Generative Sequencer (`Y`, `W`, `K`)

### Added
- **`Y` — Track Jump / Per-Track Last Step (`YEND`, `Y 1`–`Y128`):**
  - Wrap any track back to step 1 (or selection start) early (`YEND`) for true polymeters, or jump to any 1-based step (`Y 1`–`Y128`), with queued per-track pattern commits on `YEND` / `Y 1` loop boundaries.
- **`W` — Track Direction (`WFWD`–`WC20`):**
  - 31 per-track playback modes: Forward (`WFWD`), Reverse (`WREV`), Pendulum (`WPNG` / `WPND`), Converge (`WCNV`), Diverge (`WDIV`), Alternating (`WALT`), Leapfrog (`WLEP`), Step Hold (`W 2X`), Pure Random (`WRND`), Drunk Walk (`WDRK`), and all 20 non-linear step tables (`WC 1`–`WC20`).
- **`K` — Track Clock Rate (`K/ 8`–`K 4X`):**
  - 9 per-track clock dividers and multipliers (`/ 8`, `/ 4`, `/ 3`, `/ 2`, `1X`, `3/2`, `2X`, `3X`, `4X`) with automatic proportional scaling for `Gate Length` (`G`) and `Micro-Move` (`m`), while keeping Song-mode pattern boundaries and `0xF8` MIDI Clock locked to project tempo.
- **User Manual & Feature Documentation:**
  - Added [`docs/MANUAL.md`](docs/MANUAL.md), [`docs/polymeter_sequencer.md`](docs/polymeter_sequencer.md), and [`docs/low_jitter_midi_tx.md`](docs/low_jitter_midi_tx.md).

---

## - 2026-12-25
### Low-Latency Dual-Tier MIDI TX Queue & Per-Channel Transmit Priority

### Added
- **Dual-Tier MIDI Transmit Queue (`DIN` & `USB`):**
  - **High-priority queue (`hiBuf`, 256 bytes):** Isolates timing-sensitive clock, transport, and performance messages from background parameter bursts.
  - **Low-priority queue (`buf`, 1,024 bytes):** Handles background CC automation, multi-packet NRPN/RPN transactions, and SysEx frames.
  - **MIDI 1.0 Message & Transaction Integrity:** Permits System Real-Time messages (`0xF8`, `0xFA`, `0xFB`, `0xFC`, `0xFE`, `0xFF`) to interleave on byte boundaries (including mid-SysEx), protects active multi-byte messages and NRPN/RPN/SysEx transactions from mid-packet tearing, and maintains ordered descriptor retirement across ring wraparound.
  - **Incremental DIN UART Pacing & Starvation Relief:** Bounds UART lookahead (`kLoUartMaxAhead = 10`, `kHiUartMaxAhead = 24`) and enforces high-priority streak relief (`kHiPriorityMaxStreak = 8`) so sustained high-priority bursts never starve background automation.
- **Single-Row `Config > MIDI > MIDI TX priority` Configuration:**
  - Consolidated 17-entry picker supporting global **`ALL`** mode as well as independent per-channel configuration across **`CH1`–`CH16`**.
  - Displays the active profile name when all 16 channels match, or **`Custom (Per-Ch)`** when channel profiles differ.
  - Inline mode cycling (`Left/Right` or `F1/F2`), live per-mode help descriptions in Column 2, and draft editing with **`Apply (F8)`** and **`Cancel (F7)`**.
- **Four Selectable Priority Profiles:**
  - **`Balanced` (Default):** Prioritizes MIDI Clock/Transport (`0xF8`–`0xFF`), Note On/Off, Polyphonic Aftertouch, Program Change, and Pitch Bend ahead of CCs, NRPN/RPN, Channel Aftertouch, and SysEx.
  - **`Clock First`:** Prioritizes only System Real-Time sync (`0xF8`–`0xFF`) ahead of all channel voice and automation traffic.
  - **`Notes & Mod`:** Prioritizes all `Balanced` messages plus Channel Aftertouch, Mod Wheel (`CC 1`), and Sustain Pedal (`CC 64`) for expressive live performance over heavy automation.
  - **`Strict FIFO`:** Preserves strict queue arrival order without priority reordering for legacy/vintage MIDI gear.
- **EEPROM `v6` Configuration Persistence:**
  - Persists global and packed 16-channel priority settings in EEPROM extended configuration (`v6`) with full backward compatibility with `v5` records.
- **Regression & Unit Test Coverage:**
  - Expanded `midi_txq_test`, `config_screen_test`, `cpu_config_test`, and `theme_config_test` covering mode classification, Real-Time interleaving, descriptor wraparound retirement, DIN UART pacing, draft Apply/Cancel UI behavior, and `v5`/`v6` EEPROM round-trips.

---

## - 2026-12-24
### Universal Hardware Protocol Engine & On-Device Preset Manager

### Added
- **Registered Parameter Numbers (`mode=rpn`) & Multi-Protocol Templates (`Patches/MIDI/<stem>.ccmap`):**
  - Added native 7-bit & 14-bit **`mode=rpn`** (`CC 101` RPN MSB, `CC 100` RPN LSB, `CC 6` Data Entry MSB, `CC 38` Data Entry LSB) alongside `mode=cc`, 7-bit & 14-bit `mode=nrpn`, and parameterized `mode=sysex` within a single synth template (up to `64` templates and `192` parameters across `15` signal-flow group tiles per synth).
- **Expanded Multi-Manufacturer SysEx Checksum Engines & Multi-Byte Encoding:**
  - Added real-time checksum engines (`cs`) supporting **Yamaha**, **Waldorf** (7-bit additive), and **XOR** (**Korg / Ensoniq / Lexicon**) formats in addition to Roland checksums.
  - Added 14-bit (`14bit`) and split-nibble (`nib_lo_hi`, `nib_hi_lo`) multi-byte value encoding, bipolar centered readouts (`signed=1` displaying `-64..+63`), and per-slot MIDI channel overrides (`channel=1..16`).
- **Unified Page 2 Synth Editor (`I.Param`) & 16-Channel Panic (`F7`):**
  - Full-synth parameter editing on Page 2 for MIDI Instruments (`Channels 1–16` / `Instruments 48–63`), `Prog - (F5)` / `Prog + (F6)` live patch auditioning, Page 1 `CC A–CC F` macro assignment, and `F7 Panic` (aborts active preset recall and broadcasts `CC 120`, `CC 121`, and `CC 123` across all 16 channels).
- **On-Device Custom Preset Management (`Patches/MIDI/<stem>/<name>.ccpre`):**
  - `F4 Save As` with on-screen naming (storing all `192` parameter values, `CC A–CC F` macro assignments, and Program number), `F3 Save` overwrite, and `F2 Load` across up to `64` alphabetically sorted custom presets per synth.
  - Read-only `INIT` starter patch protection (`INIT.ccpre` pinned at the top of the list and protected against accidental overwrites).
- **25 Shipped Hardware Synth & Drum Machine Templates:**
  - Bundled `.ccmap` templates and `7` `INIT.ccpre` starter patches covering Yamaha DX7, MiniDexed, Mutable Instruments Ambika, Novation Nova, Modal Argon8/Cobalt8/Carbon8, Roland Alpha Juno-1/2/MKS-50, Roland JU-06, Behringer Model D & TD-3-MO, Korg Volca Kick, Roland TR-8 & TR-09, Novation DrumStation 808 & 909, Akai S3200XL & MPC2500, 1010music Bitbox mk2, Teenage Engineering OP-1, Empress ZOIA, Expert Sleepers Disting EX mk4, Axoloti Core, Conductive Labs NDLR, and Squarp Hermod.

---

## - 2026-12-24
### Initial OpenTracker Studio Release

### Added
- **Unified CC + Real-Time SysEx & NRPN Sequencing (`Patches/MIDI/<stem>.ccmap`):**
  - Turns the original Polyend Tracker into a standalone, synth programmer and parameter sequencer capable of constructing, checksumming, and transmitting parameterized MIDI System Exclusive (`mode=sysex`) and 7/14-bit `NRPN` messages per step in real time alongside standard MIDI CCs (`mode=cc`)—enabling live step-by-step automation of vintage 1980s SysEx-only synths (such as Yamaha DX7 and Roland Alpha Juno-1/2/MKS-50) and hybrid engines (MiniDexed, Akai S3200XL) directly from pattern `CC A–CC F` lanes without a computer or external MIDI translator.
  - Supports up to `64` templates and `192` parameters per synth organized into `15` signal-flow group tiles (`3 × 5` grid), dynamic `vv` value injection, integer `min..max` scaling, channel/device ID substitution (`ch`, `id`), real-time Roland checksum calculation (`cs`), `options_more=` / `options_from=` enum pooling, and `docs/midi_cc_sysex_templates.md` schema documentation.
- **Bank Select & Program Change Management (`CC 0` / `CC 32` + `0xCn pp`):**
  - Full Bank Select (`CC 0` Bank MSB / `CC 32` Bank LSB) and Program Change (`0xCn pp`) control across multi-bank hardware synthesizers—step through hardware patches live on Page 2 (`Prog -` / `Prog +` with live `P:0–127` feedback), assign `Program` (`0xFE`) to any Page 1 `CC A–CC F` slot for per-step pattern automation, and persist Program numbers inside `.ccpre` presets.
- **Unified Page 2 Synth Editor (`I.Param`) & Per-Template `.ccpre` Presets:**
  - Full-synth parameter browsing and live editing on Page 2 (`Shift + Jog` coarse `±10` stepping across up to `15` signal-flow group tiles).
  - Full `192`-parameter `.ccpre` snapshot saving and paced burst recall (with `skip_recall=1` support so vintage 1980s synth MIDI input buffers never choke during full-patch dumps), backed by external SDRAM (`OT_SDRAM_BSS`) with zero internal SRAM overhead.
- **OpenTracker `v2.2.9` Clean-Room Base:**
  - Built on clean-room **OpenTracker `v2.2.9`** (`16`-track patterns, Tracker Mini project compatibility, `3` internal synth slots, stereo sample playback, live resampling, SD-card streaming, custom `/Themes`, and USB Storage mode).
