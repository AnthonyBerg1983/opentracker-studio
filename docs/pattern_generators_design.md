# Generative & Modular Pattern Fill Suite & Step Nudge (`v1.1.3` / `OTS113`)


## 1. Required SD-Card Files & Directory Layout

Place these files on your microSD card:

- `/Firmware/PolyendTrackerOTS113.ptf` — Firmware image (exact 24-character filename).

- `/System/grids_nodes.bin` — Optional 2,400-byte 25-node Grids drum pattern table.

- `/Patches/MIDI/` — Shipped `.ccmap` synth templates & `INIT` `.ccpre` presets.


Generate `grids_nodes.bin` with `make grids-bin` (or `python3 tools/gen_grids_bin.py`):

- `build/sd-assets/System/grids_nodes.bin` -> copy to `/System/grids_nodes.bin` on your hardware SD card.

- `build/sim-sd/System/grids_nodes.bin` -> automatically built for `make sim`.


If `/System/grids_nodes.bin` is missing, < 2,400 bytes, or unreadable, `Grids Ch1–3` falls back to a built-in 96 B Node 1 pattern in Flash. All other generators and stock Fill modes run 100% from internal Flash.


## 2. Pattern & Track Step Nudge (`Rec + Up / Down`)

1. In the Pattern editor (with popups closed), hold `Rec` and press `Down` (+1 step) or `Up` (-1 step).

2. **Whole-Track Nudge (Single-Row Cursor):** Rotates steps from step 1 up to the track end—or up to the first `YEND` (`TrackJump 00`) step—while keeping `YEND` anchored on its terminal step.

3. **Selection Nudge (`Shift + Arrow` Range):** Rotates only the highlighted steps across selected tracks.

4. Press `Undo` (`Shift + Undo`) to revert.


## 3. Modular Fill Generators (`F4` Fill -> `F1` Where?)

| Mode (`Where?`) | `F2` Param | Range | Default | Behavior |
| :--- | :--- | :---: | :---: | :--- |
| **Grids Ch1** | `Map` | 1..25 | 1 | 32-step Grids drum map starting on Ch 1 (Kick); rotates Ch1->Ch2->Ch3 across tracks; accented hits (w >= 192) map to `To` in `From-To` mode. |
| **Grids Ch2** | `Map` | 1..25 | 1 | Same 25-node 32-step engine starting on Ch 2 (Snare). |
| **Grids Ch3** | `Map` | 1..25 | 1 | Same 25-node 32-step engine starting on Ch 3 (Hi-Hat). |
| **Bernoulli** | `Prob` | 1..99 % | 70 % | Mutually exclusive coin-toss routing across selected tracks (from Track 1 triggers or an even 8th-note pulse grid). |
| **Turing** | `Mutate` | 0..100 % | 15 % | 16-bit circular shift register per track; 0% locks a 16-step phrase, >0% flips feedback bits probabilistically. |
| **Shift Reg** | `Offset` | 1..8 | 1 | Analog shift register echoing Track 1 triggers (or quarter-note grid) at +Offset & +2*Offset on 1 track, or cascading across tracks. |
| **Bounce** | `Decay` | 10..95 % | 70 % | Decaying intervals (L/4 initial spacing, minimum 2 steps), rotating across selected tracks until the interval drops below 0.35 steps. |
| **Fibonacci** | `Offset` | 0..15 | 0 | 1-based Fibonacci positions (1, 2, 3, 5, 8, 13, 21, 34...) shifted by Offset + trackIndex. |
| **Prime** | `Offset` | 0..15 | 0 | 1-based Prime positions (2, 3, 5, 7, 11, 13, 17, 19, 23...) shifted by Offset + trackIndex. |
| **Automata** | `Rule` | 0..255 | 30 | 1D Wolfram ring evolution (minimum 8-cell width; e.g. Rules 30, 90, 110, 150). |
| **Clk Div** | `Mode` | Bin/Prime/Rot | Bin | Divider stack: `Bin` (/2..256), `Prime` (/2..19), or `Rot` (rotates Bin lanes every 4 steps). |

For Note fills, Bounce writes fractional step delays as Micro-move (`m`) and
decaying Volume (`V`) values into free FX slots, prioritizing Micro-move.
Volume starts at the instrument default, then follows the decay percentage
down to a minimum of 1. Existing FX are preserved; if slots are unavailable,
the corresponding generated effects are omitted. Playback timing is quantized
to sequencer microsteps. Instrument and FX fills add neither effect.
If two bounces fall on the same row, the later bounce moves to the next row
on-grid; its subsequent timing starts from that row.


## 4. Adding New Generators (`FillGenDesc`)

Write one pure function `void generateMyMode(GenContext& ctx)` in `src/core/app/pattern_ops.cpp`, add one `FillGenDesc` entry to `kAllFillModes`, and increment `kFillWhereCount` in `src/core/app/pattern_ops.h`.
