# MIDI preset banks

The Instrument Parameters preset browser lists individual `.ccpre` and `.syx`
patches in `Patches/MIDI/<stem>/`. Subdirectories of that folder are displayed
as banks and contain the same individual-patch formats. Packed multi-patch
SysEx bank files are not supported.

`INIT` is pinned in the top-level list. Other presets and bracketed bank
folders are sorted alphabetically. Open a bank with F2, encoder push or Right.
Its `Back` row returns to the top-level list; selecting a patch loads it, or
hold Shift while scrolling to move without loading. F3 saves the selected
patch and F4 Save As writes a new `.ccpre` in the bank. Both keep it open.

When a `.ccpre` and `.syx` share a name, `.ccpre` takes precedence. Loading
an individual SysEx patch imports parameters matched by the template and
recalls them using the normal paced MIDI parameter sweep.
See [MIDI templates](midi_cc_sysex_templates.md) for file limits and controls.
