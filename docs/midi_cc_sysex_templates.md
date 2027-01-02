# MIDI CC, RPN, NRPN and SysEx templates

MIDI instruments 48-63 address channels 1-16. An OpenTracker `.ccmap`
template describes parameters for an external device; the MIDI instrument's
CC A-F fields and pattern CC FX can address those slots. Without a template,
the fields retain their stock MIDI behavior. Templates and presets are
OpenTracker side files and do not change the stock project file layout.

## Files and limits

```text
Patches/MIDI/<stem>.ccmap
Patches/MIDI/<stem>/<preset>.ccpre
Patches/MIDI/<stem>/<preset-or-bank>.syx
```

The repository includes 25 `.ccmap` files and seven `INIT.ccpre` files.
Template and preset list stems are at most 17 characters. Each file must be
smaller than 16,384 bytes. Lines are truncated after 319 characters; use
`options_more` for longer option lists.

Templates support `[slot.0]` through `[slot.191]`, up to 15 groups with
7-character group names, and a shared 1,536-byte option pool. Each slot
supports up to 48 options and 32 SysEx message bytes. The template list holds
`Default` plus up to 63 names. The preset list reserves its first entry for
`INIT` and displays up to 63 other names; an `INIT` found during the directory
scan is removed from the remaining entries.

## Instrument controls

Select a MIDI instrument and press **I.Param** to open its parameters. On
page 1, CC A-F select template slots when a template is loaded. On page 2:

| Key | Action |
|---|---|
| F1 | Switch between the template and preset lists |
| F2 | Load the selected template or preset |
| F3 | Save the selected named preset; `INIT` is read-only |
| F4 | Save As, using a name entered on the keyboard |
| F5 / F6 | Send the previous / next Program Change |
| F7 | MIDI Panic: CC 120, 121 and 123 on all 16 channels |
| F8 | Return to page 1 |

Page 2 opens the preset list when a template is assigned; F1 switches between
presets and templates. Use the group tiles to select parameters and the encoder
to adjust their values. Scrolling the preset list loads each selected preset; hold Shift while
scrolling to select a save target without loading it. `INIT` cannot be
overwritten: it loads the existing preset file, or the template defaults if no
such file exists. Loading either form starts a paced recall to MIDI out.

With a bank format configured, `.syx` files larger than 512 bytes appear as
bracketed bank candidates; their format and contents are validated on opening.
F2, encoder push or Right opens a bank and recalls its first patch. The footer
shows the selected patch's position. Scroll to
recall another patch, or hold Shift to highlight it silently. Select `Back`
and press F2, encoder push, Left or Delete to return to the preset list.
F1 returns to the template list. F4 Save As uses the selected patch name and
keeps the bank open.
Only parameters represented in the bank are recalled; `skip_recall` and
channel overrides still apply. An open bank is a snapshot: reopen it to see
external edits. The snapshot shares the WAV-export buffer and is invalidated
before export.

While stopped, compatible complete templates use one 44-byte Alpha Juno APR
or 163-byte DX7 VCED message, after a short selection debounce. During playback
or with incompatible slot settings, recall remains paced per parameter.
Automatic scrolling sends changed parameters and any whose output state is
unknown; explicit loads and INIT send a full refresh. Interrupted recalls
also fall back to a full refresh.
Already queued MIDI cannot be cancelled. A changed incoming parameter during
the debounce interrupts bulk recall rather than echoing it; a rejected MIDI
transaction also displays a notice. Hardware verification is still needed.

For each CC A-F field, the sequencer first tries the stored slot number, then
the field's own slot number, provided it has a label. If neither resolves,
the normal MIDI CC or Program Change behavior applies.

## Template format

Files use INI sections and `key=value` lines; `;` starts a comment. Unknown
keys are ignored. A file must define at least one valid slot section.

### `[synth]`

| Key | Meaning |
|---|---|
| `name` | Display name, up to 31 characters |
| `channel_base` | `0` or `1`, added to the channel byte substituted for `ch` in SysEx |
| `device_id` | SysEx `id` byte, 0-127; absent defaults to 0 on the wire |
| `bank_format` | Optional `alpha_juno_bld` or `dx7_vmem`; format-specific packet headers are checked automatically |

### `[slot.N]`

| Key | Meaning |
|---|---|
| `label`, `group` | Slot label and group tile name |
| `type` | `range`, `toggle`, or `enum`; inferred if omitted |
| `mode` | `cc`, `nrpn`, `rpn`, or `sysex`; defaults to `cc` |
| `channel` | `0` inherits the instrument channel; `1..16` overrides it |
| `cc` | Controller number for `cc` mode, 0-127 |
| `nrpn_msb`, `nrpn_lsb` | Parameter number bytes, 0-127, for NRPN or RPN |
| `nrpn_14bit` | `1` sends both data-entry bytes; `0` sends only CC 6 |
| `min`, `max` | Scaled wire-value range: 0-127 for CC and 7-bit parameters, 0-16383 for 14-bit, or 0-255 for nibble SysEx |
| `default` | Initial UI value, 0-127 |
| `options` | Pipe-separated enum labels |
| `options_more` | Append more labels to this slot's existing `options` |
| `options_from` | Reuse options from an already parsed slot index |
| `signed` | `1` enables bipolar display for a range |
| `skip_recall` | `1` excludes the slot from preset recall |
| `msg` | Space-separated SysEx byte tokens |
| `encoding` | `7bit`, `14bit`, `nib_lo_hi`, or `nib_hi_lo` |
| `checksum` | `none`, `roland`, `yamaha`, `waldorf`, or `xor` |
| `cs_start`, `cs_end` | Inclusive checksum byte indices; negative values select automatic bounds that exclude framing bytes |

UI values are normalized to 0-127 and scaled onto the slot's `min..max`
wire range. Enum indices are mapped across that normalized range.
NRPN uses CC 99/98 and RPN uses CC 101/100, followed by CC 6 and, for
14-bit values, CC 38. Each slot emission is submitted as one atomic MIDI
transaction per selected port.

### SysEx tokens and checksums

`msg` accepts two-digit hexadecimal bytes and these tokens:

| Token | Substitution |
|---|---|
| `ch` | Effective zero-based MIDI channel plus `channel_base` |
| `id` | Device ID |
| `vv` | Scaled value byte; up to two occurrences |
| `cs` | Checksum byte |

For two `vv` tokens, `14bit` sends MSB then LSB; `nib_lo_hi` sends low
nibble then high nibble, and `nib_hi_lo` does the reverse. `roland` and
`yamaha` checksums use `(128 - (sum & 127)) & 127`; `waldorf` uses
`sum & 127`; `xor` uses the XOR of the included bytes masked to 7 bits.
The checksum byte itself is excluded. Set `cs_start=0` to include the first
message byte, including `F0` if present.

For example:

```ini
[synth]
name=Example
channel_base=0
device_id=0

[slot.0]
label=Cutoff
group=Filter
mode=cc
cc=74
min=0
max=127

[slot.1]
label=Parameter
group=Filter
mode=nrpn
nrpn_msb=1
nrpn_lsb=2
nrpn_14bit=1
min=0
max=16383

[slot.2]
label=SysEx
group=Filter
mode=sysex
msg=F0 7D ch vv vv F7
encoding=14bit
min=0
max=16383
```

## Preset format and recall

A `.ccpre` file contains a `[preset]` section, the matching template stem,
and optional normalized slot values, CC field assignments, and program:

```ini
[preset]
template=example
v0=64
v1=100
cc_a=0
program=42
```

On load, only supplied valid slots and fields are applied. A `program` value
is queued as a MIDI Program Change on the instrument's channel before the
paced slot recall begins, followed by two main-loop passes before the first
slot; presets without it do not send a Program Change or incur that delay.
`channel_base` and per-slot channel overrides do not change the Program
Change channel. Main-loop passes are not fixed-duration ticks, MIDI queue
priorities can reorder transmissions, and no device program-loading delay is
guaranteed. The recall skips slots marked
`skip_recall=1`; Panic cancels an active recall.

Saving uses a neighboring temporary file and backup to protect an existing
preset. The installed target remains authoritative if backup cleanup fails.

## Implementation notes

The currently active template is stored in SDRAM and published to the
sequencer after parsing. The audio path performs no file I/O or allocation.
The simulator can log MIDI output with `OT_SIM_MIDI_LOG`; host coverage is in
`tests/midi_cc_test.cpp` and `tests/midi_txq_test.cpp`.
