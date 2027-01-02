# Native SysEx Bank and Individual Preset Design

> Bank browsing is implemented for the two formats below. Hardware validation
> and independent device-captured test vectors are still needed.

## 1. Goals and scope

Support both individual patches and multi-patch `.syx` banks in
`Patches/MIDI/<stem>/` from Instrument Parameters Page 2. Loading a patch
updates `gCcTemplate.values` and recalls supported parameters to the
connected synth on the active MIDI channel.

The browser includes:

1. **`.ccpre` presets:** OpenTracker INI presets containing parameter values,
   macro values and definitions, CC A-F assignments, and an optional program.
   A `.ccpre` takes precedence over a `.syx` with the same stem.
2. **Individual `.syx` patches:** Single-patch dumps or streams of individual
   SysEx parameter messages supported by the active template.
3. **Multi-patch `.syx` banks:** Complete Alpha Juno/MKS-50 BLD or DX7 VMEM
   files when the active template selects the appropriate `bank_format`.

## 2. Verified format constraints

The [Roland Alpha Juno-2 MIDI implementation, section 3.3](https://synthfool.com/docs/Roland/Juno_Series/Roland_Alpha_Juno_2.pdf)
describes a 64-tone bulk dump as 16 messages with four tones each. Each tone
is a 32-byte packed record sent as 64 low-nibble-first MIDI data bytes. The
record combines parameter values, switch bits and six-bit name characters;
it is not laid out like the 36-parameter APR message. The packet's program
number identifies the first of its four tones. The name alphabet is A-Z,
a-z, 0-9, space and hyphen.

[Yamaha VMEM](https://raw.githubusercontent.com/probonopd/dx-specs/main/formats/VMEM.md)
stores 32 voices in a 4,104-byte SysEx packet, including a checksum. Each
voice is a 128-byte packed record, rather than the 155-byte
[VCED](https://raw.githubusercontent.com/probonopd/dx-specs/main/formats/VCED.md)
individual-voice payload. Operator and common parameters include packed
bitfields, and the ten-byte name is at record offset 118.

Existing slot `rx_offset` values address individual-patch dumps. Subtracting
the dump header length does **not** locate bank parameters in either format.
Decoding must reconstruct the individual-patch parameter layout or map the
packed fields explicitly. Validate packet headers, lengths and data, Yamaha
checksum, record numbering and missing or duplicate records before changing
values or starting recall. Unsupported or corrupt files must not recall stale
parameters.

## 3. Memory budget

The design targets no additional internal SRAM `.bss`. The fixed SDRAM BSS
section had only 320 bytes free in the measured build, so a separate
approximately 1.45 KiB index does not fit. The browser reuses the template list
buffer for bank flags and patch names while the preset list is active, and
rescans templates when returning to that list. A compact, validated bank
snapshot shares the SDRAM WAV-export stem buffer; export and preset saving
invalidate it before reuse. Reopen a bank to pick up external edits.

## 4. UI and navigation

### Top-level preset list

Column 0 contains `INIT` at index 0, followed by the alphabetical list of
`.ccpre` presets, individual `.syx` patches, and `.syx` banks for the active
template.

- Scrolling without Shift loads an individual preset and starts paced recall.
- Scrolling over a bank highlights it without transmitting the whole bank.
  F2, encoder push, or Right opens the bank.
- Shift-scroll moves the highlight without loading, allowing F3 Save to
  overwrite a selected `.ccpre` without first recalling it.
- `INIT` loads an existing INIT preset, or template defaults when none exists.

### Inside a bank

Column 0 becomes a patch list:

- Row 0 shows `.. <BankName>`; F2, encoder push, Left, or Delete exits to the
  top-level list and restores its previous selection.
- Remaining rows show up to 64 decoded patch names, with numbered fallbacks
  for unnamed entries.
- Scrolling between patch rows loads the selected patch. While stopped,
  compatible complete templates use a debounced APR or VCED message;
  otherwise recall is paced per parameter. A newer selection replaces a
  pending recall, but already queued MIDI bytes cannot be cancelled.
- Right enters the group tiles to edit parameters. F4 Save As pre-fills the
  keyboard with the selected bank patch name and saves an individual
  `.ccpre` in the top-level preset folder.
- F1 exits bank mode and switches to the templates list.

## 5. Implementation and verification

The `bank_format` key selects the fixed-format decoder; the header is checked
by that decoder rather than configured separately. Reconstructed parameters
use the documented individual-patch payload offsets, not the length of the
template's potentially shorter `dump_header` prefix.

Host tests exercise synthetic packed records, names, browser navigation and
corrupt banks. Verify against independent captured banks and hardware before
claiming device compatibility. Run the normal firmware, simulator, host and
performance checks and compare sizes to an actual baseline build.
