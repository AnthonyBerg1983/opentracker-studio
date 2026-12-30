# OpenTracker Studio User Manual

OpenTracker Studio is an open-source, clean-room firmware for the original Polyend Tracker (built on OpenTracker v2.2.9) that turns the hardware into a standalone multi-protocol synth programmer, low-jitter MIDI centerpiece, and per-track polymetric/generative sequencer.

---

## Feature Guides by Firmware Release

| Release | Firmware Image | Feature Guide | Highlights |
| :---: | :---: | :--- | :--- |
| **`v1.1.7`** | `PolyendTrackerOTS117.ptf` | [**Generative Fill Suite & Step Nudge (`Rec + Up/Down`)**](pattern_generators_design.md) | `Q` TrackStop, `N` SkipStep, `Rec + Up/Down` step nudging (preserving `YEND`), 11 modular Fill generators (`Grids Ch1-3`, `Bernoulli`, `Turing`, `Shift Reg`, `Bounce`, `Fibonacci`, `Prime`, `Automata`, `Clk Div`), and `/System/grids_nodes.bin` SD offload. |
| **`v1.1.0`** | `PolyendTrackerOTS110.ptf` | [**Per-Track Polymetric & Generative Sequencer (`Y`, `W`, `K`)**](polymeter_sequencer.md) | Per-track step jump & last step (`YEND`, `Y 1-128`), 31 playback directions (`WFWD`-`WC20`), and 9 track clock rates (`K/ 8`-`K 4X`) locked to the master clock. |
| **`v1.0.2`** | `PolyendTrackerOTS102.ptf` | [**Low-Jitter Dual-Tier MIDI TX Queue & TX Priority**](low_jitter_midi_tx.md) | Byte-boundary `0xF8` MIDI Clock interleaving (`hiBuf`/`buf`), `Config > MIDI > MIDI TX priority` (`ALL` & `CH1`-`CH16`), and `F7` 16-Channel MIDI Panic. |
| **`v1.0.1`** | `PolyendTrackerOTS101.ptf` | [**Universal MIDI Protocol Engine (`RPN`, Checksums, Routing)**](midi_cc_sysex_templates.md) | 7/14-bit `RPN` (`mode=rpn`), Roland/Yamaha/Waldorf/XOR SysEx checksums, `14bit` & split-nibble encoding, `signed=1` bipolar display, and `channel=1..16` per-slot overrides. |
| **`v1.0.0`** | `PolyendTrackerOTS100.ptf` | [**MIDI CC / NRPN / SysEx Templates & Preset Manager**](midi_cc_sysex_templates.md) | SD-card `.ccmap` templates (`Patches/MIDI/<stem>.ccmap`, up to 192 slots), Page 2 (`I.Param`) synth editor, `.ccpre` presets (`F4` Save As, `F3` Save, `F2` Load, protected `INIT`), and 25 shipped templates. |

---

## Quick Hardware Workflows

### 1. Accessing MIDI Instruments (`M01`-`M16`) & Page 2 Synth Editor (`v1.0.0`+)
1. On the **Pattern** screen, move to the **`Instr`** column and scroll past sample `48` to select **`M01`-`M16`** (Instruments `48`..`63` = MIDI Channels `1`..`16`).
2. Press **`I.Param`** (`Instrument Parameters`) once for **Page 1** (Channel, Velocity, Offset, and `CC A`-`CC F` macro slot selectors; press **`Delete`** on `CC A`-`CC F` to reset a slot to its template `default`).
3. Press **`I.Param`** a second time for **Page 2** (`F1` toggles Templates vs. Presets, `F2` Load, `F3` Save overwrite, `F4` Save As, `F5`/`F6` Program Change `-`/`+`, `F7` 16-Channel Panic, `F8` Back, plus 3x5 signal-flow group tiles and `Shift + Jog` coarse `+/-10` editing).
4. In Pattern **`FX1`/`FX2`**, use **`a`-`f`** (`CC A`-`CC F`) to automate the assigned template slots per step.

### 2. Templates (`.ccmap`) vs. Presets (`.ccpre`) & Protected `INIT` (`v1.0.0`+)
* **Templates (`Patches/MIDI/<stem>.ccmap`):** Read-only hardware parameter maps defining up to 192 controls, protocols (`cc`, `nrpn`, `rpn`, `sysex`), ranges, and checksums.
* **Presets (`Patches/MIDI/<stem>/<name>.ccpre`):** Saved patch snapshots storing all 192 parameter values, Page 1 `CC A`-`CC F` assignments, and Program Change number.
* **Protected `INIT`:** Pinned at the top of the Presets list as a read-only starter patch (`F2` Load recalls `INIT.ccpre`; `F3` Save and `F4` Save As refuse to overwrite `INIT`).

### 3. Configuring Low-Jitter MIDI TX Priority & `F7` Panic (`v1.0.2`+)
1. Open **`Config > MIDI > MIDI TX priority`** (`ALL` or `CH1`-`CH16`), cycle **`Balanced`**, **`Clock First`**, **`Notes & Mod`**, or **`Strict FIFO`** with **`Left`/`Right`** (or **`F1`/`F2`**), and press **`F8` Apply** (`F7` Cancel discards edits).
2. Press **`F7` Panic** on Page 2 at any time to abort active preset dumps and broadcast **`CC 120`** (*All Sound Off*), **`CC 121`** (*Reset All Controllers*), and **`CC 123`** (*All Notes Off*) across all 16 channels on **DIN** and **USB**.

### 4. Programming Polymeters & Polyrhythms (`v1.1.0`+)
1. Place **`YEND`** on the desired final step of any track in **`FX1`** or **`FX2`** for an independent per-track loop length.
2. Place **`W`** (`WFWD`-`WC20`) on Step 1 to set per-track playback direction (`FX2` overrides `FX1`).
3. Place **`K`** (`K/ 8`-`K 4X`) to scale track step speed relative to project tempo while keeping Song boundaries and `0xF8` MIDI Clock locked.

### 5. Pattern & Track Step Nudge (`Rec + Up / Down`) & Generative Fill Suite (`v1.1.4`+)
1. **Step Nudge:** In the **Pattern** editor, hold **`Rec`** and press **`Down`** (+1 step) or **`Up`** (-1 step) to rotate steps circularly across the active selection—or across the whole track up to any **`YEND`** (`TrackJump 00`) step while keeping `YEND` anchored.
2. **Modular Fill Generators:** Press **`F4` (`Fill`)**, press **`F1` (`Where?`)** to select modes `7..17` (**`Grids Ch1–3`**, **`Bernoulli`**, **`Turing`**, **`Shift Reg`**, **`Bounce`**, **`Fibonacci`**, **`Prime`**, **`Automata`**, **`Clk Div`**), adjust **`F2`** (encoder or proportional pad tap), and press **`F8` (`Fill`)**.
   Bounce Note fills use free FX slots for fractional Micro-move timing and decaying Volume, prioritizing timing and preserving existing effects.
3. **SD Card Files for `v1.1.7`:**
   * **`/Firmware/PolyendTrackerOTS117.ptf`:** Firmware update image.
   * **`/System/grids_nodes.bin`:** Optional 2,400-byte 25-node Grids drum map table (generated by `make grids-bin` / `python3 tools/gen_grids_bin.py` into `build/sd-assets/System/grids_nodes.bin`). If omitted, `Grids Ch1–Ch3` automatically uses its built-in Node 1 fallback.
   * **`/Patches/MIDI/`:** Optional `.ccmap` synth templates and `.ccpre` preset folders.
