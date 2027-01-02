# Changelog

All notable changes to **OpenTracker Studio** are documented in this file.

## - 2027-01-02 (`v1.1.9` / `PolyendTrackerOTS119.ptf`)

### Bidirectional MIDI Sync, Multi-Target Macros & Folder-Based Preset / Bank Browser

### Added
- **Bidirectional CC, NRPN, RPN & SysEx Parameter Sync (`App::midiByte` / `applyCcSysExRx`):** Updates live template values and Instrument Parameters UI in real time from incoming CC, 7-bit/14-bit NRPN/RPN, incoming Program Change (`0xCn pp`), single-parameter SysEx (`rx_msg=`), and bulk SysEx voice dumps (`dump_header=`, `dump_len=`, `rx_offset=`) without echoing incoming traffic back to MIDI out, plus manual dump requests via **`Shift + F2` (`dump_req=`)** and optional **`auto_dump=1`**.
- **7 Multi-Target Template Macros (`M1`–`M7`, `0xF0`–`0xF6`):** Adds up to 7 configurable macros per template (`[macro.0]`–`[macro.6]` in `.ccmap` or on-device via Page 2 group tiles) with up to 4 simultaneous CC/NRPN/SysEx targets each, signed `-100%..+100%` depth scaling, unipolar/bipolar modes, custom labels, Page 1 **`CC A–CC F`** assignment, Pattern FX readout, and `.ccpre` preset persistence.
- **Client-Side Browser Preset Converter (`docs/preset-converter/`):** Zero-dependency GitHub Pages web tool that batch-converts single `.syx` patches and multi-patch `.syx` banks (Roland Alpha Juno / MKS-50 `BLD` and Yamaha DX7 / MiniDexed `VMEM` / `VCED`) into ready-to-extract `Patches/MIDI/<stem>/<BankFolder>/<Patch>.ccpre` ZIP archives.
- **Auto-Load Preset Scrolling & `INIT` Default Recall:** Scrolling the Page 2 preset list recalls `.ccpre` and `.syx` presets automatically (hold **`Shift`** while scrolling to select a save target silently without recalling); selecting **`INIT`** recalls `INIT.ccpre` when present or resets all template parameters and macros to their defaults.
- **Native Single-Patch `.syx` & Folder-Based Bank Support:** Lists single-patch `.syx` files (`<= 16 KiB`) and subdirectories (`[BankFolder]`) inside `Patches/MIDI/<stem>/` directly in Column 0; opening a bank (`F2 Open`) displays `Back` at Row 0, patch position (`1/N`), and all `.ccpre` / `.syx` patches inside that folder, uses delta-only recall when scrolling, and saves (`F3 Save` / `F4 Save As`) directly inside the active bank folder.

---

## - 2026-12-31 (`v1.1.8` / `PolyendTrackerOTS118.ptf`)


### MIDI / Template Hardening, Preset Program Recall & Sequencer Refinements


### Fixed & Hardened

- **Atomic Sequencer CC FX & Per-Slot Channel Overrides (`Sequencer::sendCcFx`):** Routes multi-packet NRPN/RPN sequencer FX emissions through `ISequencerSink::midiSendTransaction()` (`MidiTxPolicy::kAtomic`) and honors `CcSlot::channel` (`1..16`) overrides identically to UI editing.

- **Template Parser & Shipped `.ccmap` Schema Fixes:** Raised `kMaxLine` to `320` so long enum `options=` lists never truncate, honored `cs_start=0` in SysEx checksum calculation, fixed displaced `options=` / `options_from=` keys in `modal_argon8.ccmap`, `modal_carbon8.ccmap`, `modal_cobalt8.ccmap`, and `mutable_ambika.ccmap`, and removed ignored `program_base` keys.

- **Preset Program Change Recall & Streamlined Backup Recovery:** Queues a saved Program Change (`0xCn pp`) before paced CC/SysEx recall with a two-loop-pass initial delay, and avoids redundant FAT rename round-trips during `.ccpre.bak` recovery.

- **Skip Step (`N`) Under `W 2X` & Stock Fill Pad Entry:** Advances actual rows when `Skip Step` is combined with `W 2X` (preserving `Y` and `Q` precedence), and restores 1:1 pad entry for stock Fill modes while keeping proportional mapping for modular generators.

- **Muted & Stopped Track Playhead Dimming:** Dims neighbor track step-bar playheads in the Pattern grid when a track is muted or stopped (`QOFF` / `QHLD`).


### Optimized

- **Real-Time Audio & Sequencer `-O2` Compilation:** Restored `-O2` optimization on `app.cpp` and `sequencer.cpp` for maximum DSP and sequencer CPU headroom.

- **`O(1)` Real-Time Fast-Path & Batched MIDI Panic:** Short-circuits `MidiTxQueue::popRealtime()` via `rtPendingCount` when no realtime bytes are queued, and batches `App::midiPanic()` into 16 x 9-byte atomic per-channel transactions.
---

## - 2026-12-30 (`v1.1.7` / `PolyendTrackerOTS117.ptf`)

### Per-Track Stop (`Q`), Skip Step (`N`) & MIDI / Preset Hardening

### Added
- **`Q` — Track Stop (`FxId::TrackStop = 46`, `QOFF` / `QHLD`):** Halts an individual track's playhead at the end of the step while other tracks keep playing (`QOFF` cuts active voices/MIDI notes; `QHLD` lets notes sustain), cancels pending delayed notes/arpeggios/rolls, and resumes automatically on pattern restart or Song advance.
- **`N` — Skip Step (`FxId::SkipStep = 47`, `NRND` / `N  1`–`N 16`):** Advances the track's playhead over the next `1..16` rows (or a 50% probabilistic skip on `NRND`) within active per-track loop bounds without skipping past a `Y` (`TrackJump`) target.

### Fixed & Hardened
- **Atomic Sequencer CC FX & Bounds Guards:** Bundles multi-packet NRPN/RPN sequencer FX emissions into single atomic transactions with overflow protection, and validates slot bounds and `hal_.midi` before access in `App::sendCcSlot()` and `App::stepProgram()`.
- **C++17 SDRAM Object Lifetime & 7-Bit Range Clamping:** Explicitly constructs `gCcTemplateStorage` via placement-new in `App::init()` after SDRAM setup, and clamps 7-bit CC, 7-bit NRPN/RPN, and 7-bit SysEx ranges to `0..127`.
- **Crash-Safe Preset Backup & Recovery (`App::saveCcPreset`):** Preserves existing `.ccpre` files via `.bak` backup and rollback on rename failure, and recovers interrupted saves automatically.

---

## - 2026-12-30 (`v1.1.5` / `PolyendTrackerOTS115.ptf`)


### USB Storage Re-Entry Fix


### Fixed

- **USB Mass Storage Re-Entry Recovery (`UsbStoragePort::begin`):** Clears stalled bulk IN/OUT endpoints (`usb_msc_clear_halt`), resets Bulk-Only Transport protocol state from `kHalted` (`gBot.onReset()`), and kicks the USB interrupt (`usb_msc_kick`) when re-entering USB Storage mode after an un-ejected exit.

---

## - 2026-12-29 (`v1.1.4` / `PolyendTrackerOTS114.ptf`)


### Generative & Modular Pattern Fill Suite, Step Nudge & SD Grids Offload


### Added

- **Pattern & Track Step Nudge (`Rec + Up / Down`):** Circularly rotates steps forward (`Rec + Down`) or backward (`Rec + Up`) across the active selection—or across the whole active track up to any `YEND` (`TrackJump 00`) boundary while keeping `YEND` anchored—with full Undo support.

- **11 Modular & Algorithmic Fill Generators (`F4` Fill -> `Where?` modes `7..17`):** `Grids Ch1–3` (25 maps, accent-to-`From-To`), `Bernoulli` (mutually exclusive gate routing), `Turing` (16-bit circular shift register with mutation), `Shift Reg` (analog multi-tap / cross-track cascade), `Bounce` (FPU gravity decay), `Fibonacci`, `Prime`, `Automata` (8-cell Wolfram ring), and `Clk Div` (`Bin` / `Prime` / `Rot`).

- **Zero-Heap `FillGenDesc` Registry & Optional SD Grids Offload (`/System/grids_nodes.bin`):** Unified `constexpr` descriptor table driving DSP dispatch and Fill UI metadata, plus 4-stage `IStorage::Handle` loading of the 2,400 B Grids asset (`make grids-bin`) with built-in 96 B Node 1 Flash fallback.

---

## - 2026-12-29

### MIDI TX Priority Hardening, Atomic Transactions & EEPROM `v6` Persistence Fix

### Fixed
- **EEPROM `v6` Per-Channel Persistence (`Config::fromExt`):**
  - Fixed payload-length bounds checks (`n >= 30` / `n >= 34` instead of total record size) so per-channel `MIDI TX priority` configurations (`CH1`–`CH16`) persist and reload reliably across reboots.
  - Reconciled `midiTxPriority` in `Config::sanitize()` and `Config::fromExt()` when all 16 channels share a uniform priority mode.
- **DIN UART Budget-Aware Scheduling (`MidiTxQueue::pumpDin`):**
  - Gated new transaction selection on remaining per-tier UART pacing budgets (`hiRoom > 0` / `loRoom > 0`) so an exhausted high-priority pacing window no longer strands eligible low-priority CC/SysEx traffic.
- **DIN Outstanding-Byte Idle Accounting (`retireDinOutstandingState`):**
  - Reset the DIN UART completion timestamp reference (`dinOutstandingAtUs_`) whenever the outstanding byte queue drains to empty, preventing stale idle elapsed times from prematurely retiring new bursts and ensuring wraparound-safe `micros()` tracking.

### Added
- **Per-Track Pattern Playheads (`PatternScreen::drawGridVertical`):**
  - Displays independent real-time playhead indicators across all visible tracks simultaneously during playback—drawing the full shaded trough on the focused track and batched 1 px step-bar indicators across neighboring tracks within FT81x `RAM_DL` limits.
- **Explicit Transaction Ordering Policies (`MidiTxPolicy::kAtomic` & `kSplittable`):**
  - Added `MidiTxPolicy::kAtomic` (default) to preserve complete message ordering across multi-packet transactions (using highest constituent urgency while still interleaving System Real-Time `0xF8`–`0xFF` bytes at legal byte boundaries) and `MidiTxPolicy::kSplittable` when cross-tier reordering is explicitly requested.
  - Enforced two-phase all-or-nothing queue admission and explicit MIDI status-byte framing validation (`>= 0x80`), rejecting unframed running-status payloads before queue insertion.
- **Diagnostics & Regression Coverage:**
  - Added the `rtPreemptCount` counter to `MidiTxQueue`, plus end-to-end boot/apply/reboot 16-channel tests and a 10-case `DIN` + `USB` wire-order test matrix.

---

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
