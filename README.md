# OpenTracker Studio

**OpenTracker Studio** is an open-source, clean-room firmware for the **original Polyend Tracker** (built on [OpenTracker](https://github.com) `v2.2.9`).

The intended purpose of this project is to build a personal tool for interfacing with external hardware synthesizers and tone generators—turning the Tracker into a standalone synth programmer, parameter sequencer, and low-jitter MIDI centerpiece while keeping all 16-track Tracker Mini features, internal synth engines, stereo sample playback, and USB Storage mode intact. I am sharing my work because it may also be helpful to others with similar hardware setups.

It contains no Polyend code, fonts, icons, or graphics, and is not affiliated with or endorsed by Polyend.

> **Preset Converter:** Convert supported `.syx` patches and banks to `.ccpre` files locally in your browser with the [Preset Converter](https://anthonyberg1983.github.io/opentracker-studio/preset-converter/).

> **User Manual & Feature Guides:** See **[`docs/MANUAL.md`](docs/MANUAL.md)** for complete hardware guides covering [Generative Pattern Fill & Step Nudging (`v1.1.8`)](docs/pattern_generators_design.md), [Per-Track Polymetric Sequencing (`Y`, `W`, `K`, `Q`, `N`)](docs/polymeter_sequencer.md), [Low-Jitter MIDI TX Priority & `F7` Panic](docs/low_jitter_midi_tx.md), and [MIDI CC / NRPN / SysEx Templates & Presets](docs/midi_cc_sysex_templates.md).

---

## Acknowledgments

This project is only possible thanks to the massive amount of clean-room engineering, hardware reverse-engineering, and ongoing care invested in **[OpenTracker](https://github.com)** by **`sandlbn`** and all of its contributors (`syamajala`, `bungoleena`, `idagani`, and the OpenTracker community). Every core subsystem—16-track patterns, Tracker Mini compatibility, the five internal synth engines, stereo sample playback, live resampling, SD streaming, USB Storage mode, and the host simulator—comes directly from their work.

---

## Why OpenTracker Studio? (In Plain English)

Most hardware sequencers can send basic MIDI notes and simple knob turns (MIDI CC). If you want to deeply edit a hardware synth, automate complex parameters step-by-step, or control vintage 1980s gear, you usually have to hook up a laptop, buy a dedicated MIDI translator box, or dive through endless menus on the synth itself.

**OpenTracker Studio turns your Polyend Tracker into a dedicated brain and knob-box for your entire hardware studio:**

- **Generative & Modular Pattern Fill Suite & Step Nudge (`v1.1.8`):**
  Break writer's block with 11 algorithmic Fill generators (Mutable Grids drum maps, Bernoulli gates, Turing Machine shift registers, Analog Shift Register echoes, gravity Bouncing Ball with sub-step `Micro-move` & `Volume` decay, Fibonacci, Prime, Wolfram Cellular Automata, and Clock Dividers) plus instant `Rec + Up / Down` step nudging with automatic `YEND` loop-boundary protection.
- **Polymetric & Multi-Rate Sequencing Per Track (`Y`, `W`, `K`, `Q`, `N`):**
  Break out of rigid, lock-step patterns. Set independent track lengths (`Y`), run individual tracks backward, in pendulum loops, or through 20 non-linear step patterns (`W`), and divide or multiply each track's clock speed (`K`)—all while keeping your master project tempo and outgoing MIDI clock rock-solid.
- **Sequence "Un-Sequenceable" Vintage & Complex Synths (Real-Time SysEx & NRPN):**
  Many classic synthesizers—like the **Yamaha DX7** or **Roland Alpha Juno**—were built before modern MIDI standards existed. They don't respond to normal MIDI knobs; they only understand complex **SysEx** (System Exclusive) data packets with math checksums. Almost no standalone hardware sequencer can build and send these messages live per step. OpenTracker Studio calculates them on the fly, letting you automate a DX7 operator or sweep a high-resolution filter right from your tracker pattern lanes just like any normal effect.
- **Keep Your Timing Rock-Solid When Things Get Busy (Per-Channel MIDI Priority):**
  MIDI cables can only carry one byte at a time. When you automate multiple synth knobs at once, that flood of data can clog the cable and make your drum machine's clock drift or delay your notes. OpenTracker Studio uses an intelligent two-lane traffic system: timing-critical messages (clock, notes, pitch bend) jump straight to the front of the line ahead of heavy knob automation. Even better, you can set priority rules **per MIDI channel**—so your tightest drum machine or lead synth always gets priority, while older vintage gear gets gentle, strictly ordered delivery (`Strict FIFO`) so its buffer never chokes.
- **Control Every Synth From One Screen—No Manual-Digging or Mapping One Knob at a Time:**
  On stock firmware—and most hardware sequencers—controlling external gear means flipping through a PDF manual to look up a CC number, manually assigning that single knob to a slot, and repeating that tedious process every time you want to tweak a new parameter. OpenTracker Studio eliminates that friction completely. Load a synth template and press **`I.Param`** for **full, immediate manipulation of up to 192 clearly labeled controls** on one screen—organized into clean, logical groups (Oscillators, Filter, Envelopes, LFOs, Mod Matrix) with human-readable names and values, plus room to organize custom `.ccpre` / `.syx` presets and folder-based banks directly on your SD card. Because every synth template is just a simple, plain-text file (`.ccmap`), **anyone can create a map for a new piece of gear**—or paste a synth's MIDI manual into an AI assistant to generate a ready-to-import controller map in seconds.
- **Built for Live & Studio Stability:**
  Every feature is engineered to respect the hardware's limits—using external SDRAM so internal memory stays completely untouched, pacing patch dumps so vintage synths don't freeze, and giving you a single-button **16-Channel MIDI Panic (`F7`)** if a note ever gets stuck.

---

## Key Features in OpenTracker Studio (`v1.1.9`)

### 1. Generative & Modular Pattern Fill Suite, Step Nudge & Per-Track Playheads (`v1.1.8`)

- **11 Modular Fill Generators (`F4` Fill -> `Where?` modes `7..17`):** `Grids Ch1–3` (25 drum maps via optional `/System/grids_nodes.bin` with automatic multi-track channel rotation and accent-to-`From-To`), `Bernoulli` (mutually exclusive gate routing), `Turing` (16-bit circular shift register with probabilistic mutation), `Shift Reg` (multi-tap / cross-track delayed echoes), `Bounce` (gravity decay writing fractional `Micro-move` timing and decaying `Volume` into free FX slots), `Fibonacci`, `Prime`, `Automata` (8-cell Wolfram ring), and `Clk Div` (`Bin` / `Prime` / `Rot`).

- **Pattern & Track Step Nudge (`Rec + Up / Down`):** Circularly rotates steps forward or backward across the active selection—or across the entire active track up to any `YEND` (`TrackJump 00`) boundary while keeping `YEND` anchored—with full Undo support.

- **Per-Track Pattern Playheads:** Displays real-time playback cursors across all visible tracks simultaneously during playback (automatically dimming muted or `Q`-stopped tracks).
- **USB Mass Storage Re-Entry Recovery:** Automatically clears stalled bulk endpoints and resets Bulk-Only Transport state when re-entering USB Storage mode after an un-ejected exit.

### 2. Per-Track Polymetric & Multi-Rate Sequencer (`Y`, `W`, `K`, `Q`, `N`)
- **`Y` — Track Jump / Per-Track Last Step (`YEND`, `Y 1`–`Y128`):** Wrap any track back to step 1 (or selection start) early (`YEND`) for true polymeters, or jump to any 1-based step (`Y 1`–`Y128`), with queued per-track pattern commits on `YEND` / `Y 1` loop boundaries.
- **`W` — Track Direction (`WFWD`–`WC20`):** 31 per-track playback modes: Forward (`WFWD`), Reverse (`WREV`), Pendulum (`WPNG` / `WPND`), Converge (`WCNV`), Diverge (`WDIV`), Alternating (`WALT`), Leapfrog (`WLEP`), Step Hold (`W 2X`), Pure Random (`WRND`), Drunk Walk (`WDRK`), and all 20 non-linear step tables (`WC 1`–`WC20`).
- **`K` — Track Clock Rate (`K/ 8`–`K 4X`):** 9 per-track clock dividers and multipliers (`/ 8`, `/ 4`, `/ 3`, `/ 2`, `1X`, `3/2`, `2X`, `3X`, `4X`) with automatic proportional scaling for `Gate Length` (`G`) and `Micro-Move` (`m`), while keeping Song-mode pattern boundaries and `0xF8` MIDI Clock locked to project tempo.
- **`Q` — Track Stop (`QOFF`, `QHLD`):** Halts an individual track's playhead at the end of the step while other tracks keep playing (`QOFF` cuts active voices/MIDI notes; `QHLD` lets notes sustain), resuming on pattern restart or Song advance.
- **`N` — Skip Step (`NRND`, `N  1`–`N 16`):** Skips forward `1..16` rows (or a 50% probabilistic skip on `NRND`) within active per-track loop bounds.

### 3. Low-Latency Dual-Tier MIDI TX Queue & Per-Channel Priority
- **Dual-Tier Priority Arbitration (`DIN` & `USB`):** Separates outbound traffic into a **256-byte high-priority ring (`hiBuf`)** for MIDI Clock, transport, notes, pitch bend, and program changes, and a **1,024-byte low-priority ring (`buf`)** for CC automation, multi-packet NRPN/RPN transactions, and SysEx frames.
- **MIDI 1.0 Framing & Transaction Integrity:** Allows System Real-Time messages (`0xF8`, `0xFA`, `0xFB`, `0xFC`, `0xFE`, `0xFF`) to interleave at byte boundaries (including mid-SysEx) while protecting active multi-byte messages and NRPN/RPN/SysEx transactions from mid-packet tearing.
- **Single-Row Global & Per-Channel Configuration (`Config > MIDI > MIDI TX priority`):**
  - Choose **`ALL`** (Omni) or configure **`CH1`–`CH16`** individually with **`Balanced`** (default), **`Clock First`**, **`Notes & Mod`**, or **`Strict FIFO`** (displaying **`Custom (Per-Ch)`** when channels differ).

### 4. Universal Hardware Protocol Engine (`Patches/MIDI/<stem>.ccmap`)
- **Multi-Protocol Parameter Support & Atomic Sequencer Routing:** Mix standard `mode=cc`, 7-bit & 14-bit `mode=nrpn` (`CC 99/98` + `CC 6/38`), `mode=rpn` (`CC 101/100` + `CC 6/38`), and parameterized `mode=sysex` side by side inside a single synth template—with atomic multi-packet sequencer FX framing and per-slot `channel=1..16` overrides active during both UI editing and pattern playback.
- **Multi-Manufacturer SysEx Checksums & Multi-Byte Encoding:** Built-in real-time checksum engines (`cs`) for Roland, Yamaha, Waldorf (7-bit additive), and XOR (Korg / Ensoniq / Lexicon), plus `14bit` and split-nibble (`nib_lo_hi`, `nib_hi_lo`) value encoding, bipolar readouts (`signed=1`), and per-slot channel overrides (`channel=1..16`).
- **Up to 64 Templates & 192 Parameters per Synth:** Human-readable plain-text INI maps organized into up to 15 signal-flow group tiles (`3 × 5` grid), documented in [`docs/midi_cc_sysex_templates.md`](docs/midi_cc_sysex_templates.md).

### 5. Unified Page 2 Synth Editor (`I.Param`) & On-Device Preset Manager
- **Bank Select & Program Change Management:** Full Bank Select (`CC 0` MSB / `CC 32` LSB) and Program Change (`0xCn pp`) support—step through hardware patches live (`Prog -` / `Prog +`), assign `Program` to Page 1 **`CC A–CC F`** for per-step pattern automation, and store Program numbers inside `.ccpre` presets.
- **Full-Synth Control on One Screen:** Press **`I.Param`** on any MIDI instrument (`Channels 1–16` / `Instruments 48–63`) to browse templates, jump across signal-flow group tiles, assign top controls to **`CC A–CC F`** on Page 1 for per-step pattern automation, or broadcast **16-Channel MIDI Panic (`F7`)**.
- **On-Device Custom Presets (`Patches/MIDI/<stem>/<name>.ccpre`):** Save (`F4 Save As`), overwrite (`F3 Save`), and recall (`F2 Load`) up to 64 custom patches per synth (storing all 192 parameter values, `CC A–CC F` macro assignments, and Program number), with read-only **`INIT`** starter patch protection.
- **Bidirectional CC, NRPN, RPN & SysEx Sync:** Updates template controls and UI in real time from incoming CC, 7-bit/14-bit NRPN/RPN, Program Change, single-parameter `rx_msg=`, and bulk SysEx dumps (`dump_header=`, `dump_len=`, `rx_offset=`) without echoing back to MIDI out, plus manual **`Shift + F2`** dump requests (`dump_req=`) and **`auto_dump=1`**.
- **7 Multi-Target Template Macros (`M1`–`M7`, `0xF0`–`0xF6`):** Configure up to 7 macros per template (via `.ccmap` or Page 2 group tiles) with up to 4 simultaneous CC/NRPN/SysEx targets each, signed `-100%..+100%` depth scaling, unipolar/bipolar modes, Page 1 **`CC A–CC F`** assignment, Pattern FX readout, and `.ccpre` persistence.
- **Preset Browsing:** Page 2 opens presets for an assigned template. Scrolling recalls changed parameters automatically; hold Shift to select without recalling. Explicit loads refresh all eligible slots. `INIT` recalls the template defaults when no INIT file exists.
- **Native SysEx Presets:** The same browser lists `.syx` files in the template's preset folder; `.ccpre` wins for duplicate names. Files must be under 16 KiB and contain a packet matching the template. Loading decodes supported parameters; parameters absent from the file retain their previous values. Unmatched raw data is not sent.
- **Preset Banks:** Subfolders of a template's preset folder appear as bracketed banks. Browse individual `.ccpre` and `.syx` patches inside; F3 saves and F4 Save As writes a `.ccpre` in the same bank. Multi-patch binary `.syx` banks are not supported.
- **25 Shipped Synth & Drum Machine Templates:** Includes templates and `INIT` patches for Yamaha DX7, MiniDexed, Mutable Instruments Ambika, Novation Nova, Modal Argon8/Cobalt8/Carbon8, Roland Alpha Juno-1/2/MKS-50, Roland JU-06, Behringer Model D & TD-3-MO, Korg Volca Kick, Roland TR-8 & TR-09, Novation DrumStation 808 & 909, Akai S3200XL & MPC2500, 1010music Bitbox mk2, Teenage Engineering OP-1, Empress ZOIA, Expert Sleepers Disting EX mk4, Axoloti Core, Conductive Labs NDLR, and Squarp Hermod.

### 6. Full OpenTracker `2.2.9` Platform Base
- **16-Track Sequencer & Tracker Mini Compatibility:** 16-track patterns, `.mt` project compatibility, and `.patch` synth presets.
- **5 Internal Synth Engines (`S1–S3`):** `ACD`, `VAP`, `PERC`, `FAT`, and `WTFM`.
- **Stereo Samples & Live Resampling:** Stereo WAV playback, slice/beat-slice modes, zero-crossing markers, live resampling from mix/track/Line In, and optional SD-card streaming (`Stream from card`).
- **USB Storage Mode & Custom Themes:** Mount the SD card over USB (`Config > USB > USB Storage`) and load custom `/Themes`.
- **Memory & Footprint (`v1.1.9`):** Uses fixed static and external SDRAM buffers with no additional dynamic heap allocation for TX rings, templates, presets, or polymeter state.

---

## Installation

1. Download **`PolyendTrackerOTS119.ptf`** and **`Patches.zip`** from the [Latest Release](https://github.com).
2. Copy **`PolyendTrackerOTS119.ptf`** into `/Firmware/` on your microSD card (keep the exact 24-character filename).
3. Copy **`build/sd-assets/System/grids_nodes.bin`** into `/System/grids_nodes.bin` on your microSD card to enable all 25 Grids drum maps (optional; falls back to built-in Node 1 if omitted).
4. Extract the `Patches/MIDI/` folder from **`Patches.zip`** to the root of your microSD card.
5. On your Polyend Tracker, open **Config > Firmware > Firmware update**, select **`PolyendTrackerOTS119.ptf`**, and confirm.

*(Tip: Keep your stock `PolyendTracker_1.9.2.ptf` in `/Firmware/` as a backup for emergency pinhole recovery.)*

See [`CHANGELOG.md`](CHANGELOG.md) for the full version history across `v1.0.0`–`v1.1.9`.

---

## Clean Room & License

OpenTracker Studio stays strictly clean-room under the **Apache-2.0 License** (`LICENSE`). It contains no Polyend proprietary source code, fonts, icons, or graphics; only the MIT-licensed `.ptfx` sample-editor plugin SDK interface in `third_party/` is used under its license terms. See [`AGENTS.md`](AGENTS.md) for details.
