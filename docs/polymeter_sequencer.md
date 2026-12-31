# Per-Track Polymetric & Generative Sequencer (v1.1.0)

**Introduced in:** OpenTracker Studio v1.1.0  
**FX Commands:** `Y` (Track Jump), `W` (Track Direction), `K` (Track Clock)  
**Where Used:** Pattern screen `FX1` and `FX2` columns on any of the 16 tracks

---

## How It Works

In standard tracker playback, all 16 tracks advance forward together at 48 microsteps per step and wrap at the same global pattern length. OpenTracker Studio decouples per-track step navigation from the master project clock:

* **Master Clock Invariance:** Song-mode pattern boundaries (`masterPos_`) and outgoing/incoming MIDI Clock (`0xF8`) stay strictly locked to your project BPM and base pattern length.
* **Per-Track Independence:** Each of the 16 tracks maintains its own step cursor, clock rate (`stepMicros`), and active direction (`W`).
* **Multi-Track Visual Playheads:** During playback, all visible tracks display their own live step playhead simultaneously—the focused track shows the full shaded trough while neighboring visible tracks display a crisp step-bar indicator so you can see every track's polymeter, direction, and clock rate at once.

---

## 1. `Y` — Track Jump / Per-Track Last Step

Controls **where** a track steps next after playing the current step.

| Display | Value | Behavior |
| :---: | :---: | :--- |
| **`YEND`** | `0` | **Per-Track Last Step:** Wraps this track back to step 1 (or selection start) immediately after playing this step. |
| **`Y  1`** – **`Y128`** | `1`–`128` | **Step Jump:** Jumps this track to the specified 1-based step number (clamped to the active pattern or selection bounds). |

### Use Cases
* **Evolving Polymeters (`YEND`):** Keep Track 1 on a 16-step kick/snare groove, place **`YEND`** on Step 7 of Track 2 (hi-hats), and place **`YEND`** on Step 5 of Track 3 (bassline).
* **Internal Turnarounds (`Y 1`–`Y128`):** Jump past a silent gap or loop an internal 4-step turnaround (`Y 9` on Step 12) inside a longer 32-step pattern.

---

## 2. `W` — Track Direction

Sets **how** a track steps through its active loop bounds. Once triggered, the direction persists on that track until another `W` command runs, a pattern switch occurs, or playback stops.

| Display | Value | Mode Name | Step Order Example (4-Step Loop: 1-2-3-4) |
| :---: | :---: | :--- | :--- |
| **`WFWD`** | `0` | **Forward** *(Default)* | 1 -> 2 -> 3 -> 4 -> 1 -> 2... |
| **`WREV`** | `1` | **Reverse** | 4 -> 3 -> 2 -> 1 -> 4 -> 3... |
| **`WPNG`** | `2` | **Pendulum (No Repeat)** | 1 -> 2 -> 3 -> 4 -> 3 -> 2 -> 1 -> 2... |
| **`WPND`** | `3` | **Pendulum (Repeat Ends)** | 1 -> 2 -> 3 -> 4 -> 4 -> 3 -> 2 -> 1 -> 1... |
| **`WCNV`** | `4` | **Converge (Outside -> In)** | 1 -> 4 -> 2 -> 3 -> 1 -> 4... |
| **`WDIV`** | `5` | **Diverge (Inside -> Out)** | 2 -> 3 -> 1 -> 4 -> 2 -> 3... |
| **`WALT`** | `6` | **Alternating (Odd -> Even)** | 1 -> 3 -> 2 -> 4 -> 1 -> 3... |
| **`WLEP`** | `7` | **Leapfrog (+2 / -1)** | 1 -> 3 -> 2 -> 4 -> 3 -> 1 -> 4 -> 2... |
| **`W 2X`** | `8` | **Step Hold (2x)** | 1 -> 1 -> 2 -> 2 -> 3 -> 3 -> 4 -> 4... |
| **`WRND`** | `9` | **Pure Random** | Jumps to a random step within the loop on every step. |
| **`WDRK`** | `10` | **Drunk Walk (Brownian)** | Moves -1, 0, or +1 step randomly (clamped to loop bounds). |
| **`WC 1`**–**`WC20`** | `11`–`30` | **Non-Linear Step Tables** | Follows OpenTracker 20 built-in 128-step generative/roll tables wrapped into the track loop bounds. |

### Use Cases & Precedence
* **Symmetrical Arpeggios (`WPNG` / `WPND` / `WCNV` / `WDIV`):** Turn a 4-note ascending motif into a bouncing or outside-in arpeggio without programming return notes.
* **Call-and-Response Melodies (`WALT` / `WLEP`):** `WALT` plays odd-numbered steps (1, 3, 5, 7) before even-numbered steps (2, 4, 6, 8); `WLEP` weaves a +2 / -1 motif across 2 x length steps.
* **Organic Percussion (`WRND` / `WDRK`) & Table Sequencing (`WC 1`–`WC20`):** Use `WDRK` for subtle adjacent step wandering or `WC 1`–`WC20` to run non-linear step/roll tables directly in Pattern mode.
* **Precedence:** When both `FX1` and `FX2` contain a `W` command on the same step, **`FX2` overrides `FX1`**. In Performance mode, Performance `Pattern Play Mode` takes temporary precedence over pattern `W` until set back to `Fwd`.

---

## 3. `K` — Track Clock Rate

Scales **when** a track advances relative to the project tempo (`1X` = 1 step per global step = 48 microsteps). Persists on that track until another `K` command runs, a pattern switch occurs, or playback stops.

| Display | Value | Speed Ratio | Track Steps per Global Step | Microsteps per Track Step |
| :---: | :---: | :---: | :--- | :--- |
| **`K/ 8`** | `0` | `1/8x` | 1 step every 8 global steps | `384` |
| **`K/ 4`** | `1` | `1/4x` | 1 step every 4 global steps | `192` |
| **`K/ 3`** | `2` | `1/3x` | 1 step every 3 global steps | `144` |
| **`K/ 2`** | `3` | `1/2x` | 1 step every 2 global steps | `96` |
| **`K 1X`** | `4` | `1x` *(Default)* | 1 step per global step | `48` |
| **`K3/2`** | `5` | `1.5x` | 3 track steps every 2 global steps | `32` |
| **`K 2X`** | `6` | `2x` | 2 track steps per global step | `24` |
| **`K 3X`** | `7` | `3x` | 3 track steps per global step | `16` |
| **`K 4X`** | `8` | `4x` | 4 track steps per global step | `12` |

### Use Cases
* **True Polyrhythms (`K3/2` / `K 3X` / `K/ 3`):** Run Track 1 at **`K 1X`** (4 steps = 1 beat) while Track 2 runs **`K3/2`** with **`YEND`** on Step 3 (3 steps in half a bar / 6 steps per bar) or **`K 3X`** (triplet subdivisions) for tight 3-against-2 and 3-against-4 polyrhythms.
* **Multi-Bar Pads & Basslines (`K/ 4` / `K/ 8`):** Stretch a 16-step chord progression across 8 bars (`K/ 8`) while drums run at `K 1X`.
* **Ratchet Fills (`K 2X` / `K 3X` / `K 4X`):** Switch a percussion track to `K 3X` or `K 4X` on the last two steps of a bar for rapid fills, then back to `K 1X` on Step 1.
* **Proportional Step Timers:** `Gate Length` (`G`) and `Micro-Move` (`m`) automatically scale to each track active `stepMicros - 1` (11 microsteps at `4X`, 47 at `1X`, 383 at `/ 8`).

---

## 4. Per-Track Stop (`Q`) & Skip Step (`N`) (`v1.1.7`+)

- **`Q` — Track Stop (`QOFF` / `QHLD`):** Halts an individual track's playhead at the end of the step while all other tracks continue playing. `QOFF` (`0`) cuts the active voice or MIDI note; `QHLD` (`1`) lets it sustain or decay naturally. Pending delayed notes, arpeggios, and rolls do not retrigger after the stop. Automatically resumes when the pattern loops or changes in Song mode.

- **`N` — Skip Step (`NRND`, `N  1`–`N 16`):** Skips forward `1..16` steps immediately at the end of the current step (wrapping cleanly within the track's active loop bounds), or chooses a 50% probabilistic skip when set to `NRND` (`0`).

  With `W 2X`, `N` skips rows rather than consuming hold phases; the landing row starts a new hold.

  On a row with `Y`, the jump destination takes precedence over `N`. On a row with `Q`, the track stops on that row instead of applying the skip.
