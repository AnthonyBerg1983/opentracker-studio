# Low-Jitter Dual-Tier MIDI TX Queue, Priority & Panic (v1.0.2)

**Introduced in:** OpenTracker Studio `v1.0.2` (`F7` Panic introduced in `v1.0.0`)  
**Menu Path:** `Config > MIDI > MIDI TX priority`

---

## How It Works

Version 1.0.2 replaces single-FIFO MIDI transmission with a **dual-tier priority transmit engine** across both **DIN MIDI** and **USB MIDI**, eliminating head-of-line blocking when timing-critical messages compete with queued CC automation, NRPN/RPN transactions, or SysEx dumps:

* **High-Priority Queue (`hiBuf`, 256 B):** Holds timing-sensitive clock, transport, and performance messages.
* **Low-Priority Queue (`buf`, 1,024 B):** Holds background CC automation, multi-packet NRPN/RPN transactions, and SysEx frames.
* **Byte-Boundary Real-Time Interleaving:** MIDI System Real-Time messages (`0xF8` Clock, `0xFA` Start, `0xFB` Continue, `0xFC` Stop, `0xFE` Active Sensing, `0xFF` Reset) interleave on byte boundaries—even mid-frame during multi-byte SysEx or NRPN transfers—per the MIDI 1.0 specification.
* **Atomic Transaction Protection & Starvation Relief:** Multi-byte Channel Voice messages and NRPN/RPN/SysEx transactions never tear mid-packet, DIN UART lookahead is bounded (`kLoUartMaxAhead = 10`, `kHiUartMaxAhead = 24`), and high-priority streak relief (`kHiPriorityMaxStreak = 8`) ensures sustained bursts never starve background automation.

---

## Single-Row MIDI TX Priority Configuration (`Config > MIDI > MIDI TX priority`)

1. Navigate to **`Config > MIDI > MIDI TX priority`** (17 options: `ALL` and `CH1`-`CH16`).
2. Status shows the active profile name when all 16 channels match, or **`Custom (Per-Ch)`** when per-channel overrides differ.
3. Use **Left / Right** (or **`F1` / `F2`**) to cycle profiles inline with live on-screen help text in Column 2.
4. Press **`F8` Apply** to commit and persist to EEPROM `v6`, or **`F7` Cancel** to discard uncommitted draft edits.

---

## Priority Profiles

| Profile | High-Priority Tier (`hiBuf`) | Low-Priority Tier (`buf`) | Best Use Case |
| :--- | :--- | :--- | :--- |
| **`Balanced`** *(Default)* | MIDI Clock/Transport (`0xF8`-`0xFF`), Note On/Off, Poly Aftertouch, Program Change, Pitch Bend | CC automation, NRPN/RPN, Channel Aftertouch, SysEx | General studio setups mixing clock, notes, and parameter automation. |
| **`Clock First`** | MIDI System Real-Time Clock & Transport (`0xF8`-`0xFF`) only | All Channel Voice messages, CC/NRPN/RPN, SysEx | Slaving external sequencers, drum machines, or modular clock dividers. |
| **`Notes & Mod`** | All `Balanced` high-priority messages plus Channel Aftertouch, Mod Wheel (`CC 1`), and Sustain (`CC 64`) | Remaining CC automation, NRPN/RPN, SysEx | Live keyboard/pad playing and expressive performance modulation. |
| **`Strict FIFO`** | Disabled (strict arrival order) | All messages in exact enqueue order | Legacy hardware requiring strict sequential ordering between notes and SysEx/NRPN. |

---

## Global 16-Channel MIDI Panic (`F7`)

Press **`F7` Panic** on Page 2 (`I.Param`) at any time to immediately silence stuck notes or runaway external synths:

* **Queue & Recall Abort:** Immediately stops any active `.ccpre` preset recall dump.
* **16-Channel Broadcast (DIN & USB):** Transmits **`CC 120`** (*All Sound Off*), **`CC 121`** (*Reset All Controllers*), and **`CC 123`** (*All Notes Off*) across all 16 MIDI channels on both **DIN MIDI** and **USB MIDI**.
