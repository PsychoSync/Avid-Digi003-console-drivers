# Digi 003 Console native protocol: reverse-engineering reference

Research date: 2026-10-23. This is an independently written description of
observable interfaces, recovered formats and implementation requirements.
It contains no proprietary source or decompiler listings.

## 1. Scope, evidence and limits

### Passive Pro Tools 10 host capture tools (2026-10-31)

[Capture wrapper](../../../../tools/digi003-pt-capture.sh),
[legacy CoreMIDI collector](../../../../tools/digi003-pt-capture.c), and
[offline Python parser](../../../../tools/digi003-pt-parse.py) provide a
separate capture path for a machine running the official Avid driver.
The collector uses legacy CoreMIDI APIs and requires a compatible Apple
command-line compiler. The parser uses only the standard library and supports
Python 2.7/3 syntax; only Python 3 execution has been validated here.

This is **CoreMIDI RX observation, not FireWire sniffing**. It connects to one
explicit source unique ID without creating a MIDI output port, virtual route
or driver client. Existing Pro Tools routes are not changed. It cannot observe
Pro Tools' output/LED/motor/LCD commands merely by subscribing to the source.
If native input bypasses CoreMIDI on that host, a quiet capture does not prove
the control stream is inactive. TX tracing needs separate verified facilities
or an explicitly approved routing arrangement.

List sources first, without touching the physical controls:

```sh
sh tools/digi003-pt-capture.sh --list
```

After owner readiness, select the actual control input ID from that list
(do not assume output Port 3 is the input index). For example:

```sh
# Replace SOURCE_ID with the listed CoreMIDI unique ID.
# Use fresh output filenames; preserve stderr and raw JSONL.
sh tools/digi003-pt-capture.sh --source SOURCE_ID 60 > rx.jsonl 2> rx.stderr
python tools/digi003-pt-parse.py rx.jsonl > decoded.jsonl
```

Raw records preserve byte chunks, source ID, packet/receive host ticks and
Mach timebase. Long packets are split into 256-byte chunks without changing
their packet timestamp. They are not MIDI message boundaries. The callback
uses atomic nonblocking pipe writes; a full pipe increments the drop count.
Sequence gaps invalidate parser framing. The final capture summary reports
tail drops too; any collector drop or I/O failure returns a nonzero exit.
Abrupt termination may omit the summary: retain that as an incomplete capture,
not proof of losslessness. CoreMIDI delivery itself is not wire-loss audited.

The parser keeps running status and partial messages per source, preserves
SysEx and realtime messages, reports interrupted/invalid framing and retains
unknown messages. Native switch/fader/encoder/jog/shuttle interpretations are
labelled `native_input_candidate`; physical actions and selected protocol mode
must confirm them. It does not normalize Note On velocity zero to Note Off.
Messages spanning chunks carry the timestamp of their completing chunk.

No-hardware validation commands:

```sh
sh tools/digi003-pt-capture.sh --self-test > synthetic.jsonl
python tools/digi003-pt-parse.py synthetic.jsonl
python tools/digi003-pt-parse.py --self-test
```

Local checks passed: strict C compilation, long-packet chunk traversal,
explicit pipe-overflow detection, synthetic collector-to-parser SysEx replay
and seven parser regressions. No CoreMIDI endpoint/client is created by the
collector self-test. Remote deployment and real capture remain unverified:
the first SSH attempt to the owner-provided Pro Tools host failed authentication.
Do not request a password or private-key contents in chat. Establish SSH key
access, inspect the remote OS/toolchain/endpoints, then obtain readiness before
a bounded physical surface test. Do not replay captured messages to the 003.

#### Mountain Lion remote qualification

After owner-authorized installation of Apple's April-2014 Mountain Lion
Command Line Tools, the helper compiled with Apple LLVM 5.1
(`clang-503.0.40`) on OS X 10.8.5. The synthetic collector test and all seven
parser regressions passed with the host's Python 2.7.2. No full Xcode selection
was required for direct `/usr/bin/clang` compilation.

The remote machine exposed online sources Port 1 and Port 3 (Control).
The latter's observed unique ID was `2028553766` (re-enumerate on future runs).
The system bundle's loaded `Avid00FamilyU` was **11.1.1**; a separate
`/Library/Extensions` copy was 11.2.1. The 11.1.1 and analyzed 11.2.1
executables have byte-identical `__TEXT,__text` sections, so the static
transport code analysis matches the loaded host version; see the
[kernel cross-version verification](KERNEL_SETTINGS_RESEARCH.md#cross-check-against-the-pro-tools-10-hosts-loaded-driver).
DigiDal was loaded as 10.3.9f207. Inspected Avid bundle plists contained no
obvious debug/verbose switch, and the bounded binary-string search found no
matching enable-log flags. This is not proof that diagnostic facilities are
absent. No guessed preferences or driver files were changed.

With explicit owner readiness, a 60-second passive control-input capture
produced **88 MIDI messages: 12 switch messages and 76 encoder messages**.
Collector accounting reported 88 attempted chunks, zero dropped chunks and
zero observed sequence gaps; parsing reported no framing errors. Examples
include `90 00 40` / `90 00 00` (column 0, row 0, press/release) and
`90 02 40` (column 0, row 2, press). Physical action/address qualification
still requires the owner's corresponding observations.

Evidence in the existing Tahoe session files directory:
`control-rx-20261031-2137.jsonl`,
`control-rx-20261031-2137.stderr`, and
`control-rx-20261031-2137-decoded.jsonl`. These are source-side CoreMIDI
records, not outgoing Pro Tools feedback or raw FireWire packets.

#### Initialized Pro Tools batches (2026-10-31)

The owner clarified that the preceding capture occurred before Pro Tools had
properly initialized the surface. The following separately readiness-approved
batches used the initialized surface. All reported zero collector drops and
no parser errors; these are CoreMIDI input observations, not PT output captures.

| Batch | Messages | Captured result / physical qualification |
| --- | ---: | --- |
| Untouched baseline, 60 s | 0 | Owner confirmed stable LCD/LEDs and no unexpected movement/audio problem |
| Select/Solo/Mute, 90 s | 48 | Exactly one press/release for each column 0–7, rows 0/1/2; owner confirmed expected actions |
| Eight encoders, 90 s | 254 | Columns 0–7, row 4, deltas -1/+1; owner confirmed expected pan/ring response |
| Initially labelled jog, 60 s | 115 | Actually shuttle, column 14/row 13, values -7 through +7; owner clarified outer-ring movement and displayed Shuttle mode, confirmed PT/003 time and cursor response |
| Separate inner jog, 60 s | 268 | Column 14/row 14, 153 deltas -1, 114 deltas +1, one -2; owner confirmed expected cursor response |
| First manual fader batch, 120 s | 760 | 717 positions and 43 row-3 switch/touch events; only one PT track was assigned, and owner reported unassigned faders returning automatically. Not an eight-track qualification |
| Corrected eight-track manual faders, 120 s | 501 | 486 positions and 15 row-3 switch/touch events; all eight columns observed, channels 2–8 had touch on/off pairs, channel 1 only touch release. Final physical response not yet confirmed |

Both fader batches had separate approval for manual movement, stopped playback,
automation OFF and hands-clear precautions; the collector sent no motor
commands. The owner created seven additional tracks before the corrected
batch. Preserve the one-track motor-return observation rather than attributing
it to corrupted input. Channel-1 touch onset remains unqualified in both
captures; do not infer its cause from the missing event.

Corrected fader position ranges (10-bit decoded values), channels 1–8:
483–546, 772–962, 771–960, 772–929, 771–952, 771–948, 772–926, 772–932.
These sampled manual ranges do not qualify full travel or motor accuracy.

Raw JSONL, decoded JSONL and stderr for all seven batches were preserved in
`pt-initialized-tests-20261031.tar` in the existing Tahoe session files
directory, with corresponding `pt-initialized-*` files on the MacBook under
`~/digi003-diagnostics`. The owner ended the test actions during the final
bounded capture; it then completed normally. No further hardware batch was
started. Outgoing LCD/LED/motor feedback remains unobserved by this listener.

The owner subsequently confirmed normal response and no unwanted motor returns
in the corrected eight-track batch. A separately approved fader-1 touch test
was ended on the owner's "done" instruction using SIGINT to the verified
capture PID. It recorded three complete `90 03 40` / `90 03 00` touch pairs
and five position messages spanning 541–545, with zero collector drops and
no parser errors. This closes the previously missing channel-1 touch-on
observation; the small position changes do not establish intentional movement,
motor motion or mechanical jitter. Evidence: `pt-touch1-20261031-2215.tar`
in the existing Tahoe session files directory.

A subsequent encoder-cap batch, separately readiness-approved and stopped on
"done", recorded zero messages and zero collector drops. The owner confirmed
the knobs did not click or appear pressable, described them as non-capacitive,
and observed no PT/003 change. No encoder-press mapping is established; do not
continue asking for cap-press tests without new hardware evidence. This
negative observation does not independently measure capacitive circuitry.
Evidence: `pt-encoder-caps-20261031-2217.tar` in the session files directory.

The separately approved Console View/Position batch, stopped on "done",
recorded exactly 16 switch messages: one press/release pair each for column
10, rows 0–7 (requested Pan, Send, Insert, Position A–E order). Press bytes
were `90 rr 4A`, release bytes `90 rr 0A`. Collector drops and parser errors
were zero. Final physical PT/display behavior has not yet been confirmed.
Evidence: `pt-view-position-20261031-2222.tar` in the session files directory.

The owner confirmed expected Console View/Position response with no unexpected
behavior. The next separately approved Channel View capture, stopped on
"done", recorded exactly eight switch messages: one press/release pair each
at column 11, rows 0–3 (requested EQ, Dynamics, Insert, Pan/Send order).
Press bytes were `90 rr 4B`, release bytes `90 rr 0B`; collector drops and
parser errors were zero. Final physical Channel View behavior remains to be
confirmed. Evidence: `pt-channel-view-20261031-2224.tar` in session files.

The owner confirmed expected Channel View behavior. The separately approved
navigation/display batch, stopped on "done", recorded ten switch messages:
one press/release each at column 11, rows 4–8, in requested Page Left, Page
Right, Master Bypass, ESC, Display Mode order (`90 rr 4B` / `90 rr 0B`).
Collector drops and parser errors were zero; final physical response remains
to be confirmed. Evidence: `pt-navigation-20261031-2229.tar` in session files.

The owner confirmed expected navigation/display behavior. The next fader-mode
batch had separate hands-clear approval for possible PT-driven motor movement.
It ended at its five-minute safety limit, recording ten switch messages:
one press/release pair each at column 13, rows 0–4 in requested Flip, Mstr
Faders, Bank, Nudge, Zoom order (`90 rr 4D` / `90 rr 0D`). Collector drops
and parser errors were zero. Physical response and resulting modes remain
unconfirmed; no automatic restoration or next hardware test was performed.
Evidence: `pt-fader-modes-20261031-2231.tar` in the session files directory.

The owner confirmed expected fader-mode response. The separately approved
window-button capture recorded 12 messages with zero collector drops or parser
errors. Ordered press/release pairs were column/row 14/0, 13/1, 14/0, 14/1,
14/2, 14/12. The requested Plug-in, Mix, Edit, Mem Loc addresses are present,
but Plug-in appears twice and an extra 13/1 pair matches the previously
observed Mstr Faders address. Do not call this an exact four-button sequence
or infer why the extra presses occurred before owner clarification.
The capture was stopped/confirmed ended on "done"; no next test was started.
Evidence: `pt-windows-20261031-2238.tar` in the session files directory.

The owner clarified the extra window-batch actions: Plug-in, then Mstr Faders
to disable that mode, followed by the requested four-button test sequence.
This accounts for all six captured pairs; the owner confirmed expected
response with no unexpected behavior. The capture includes preparation
actions, not unexplained duplicate/spurious input.

The separately approved modifier-only batch ended at its five-minute safety
limit and recorded eight switch messages: one press/release pair each at
column 10, rows 8–11 in requested Shift, Option, Control, Command order
(`90 rr 4A` / `90 rr 0A`). Collector drops and parser errors were zero.
Physical labels and response remain subject to owner confirmation; modifier
combinations were not tested. No next capture was started automatically.
Evidence: `pt-modifiers-20261031-2245.tar` in the session files directory.

The owner confirmed expected modifier behavior. The separately approved
arrow-button capture, stopped/confirmed ended on "done", recorded eight
switch messages: one press/release pair each at column 13, rows 5–8 in
requested Left, Right, Up, Down order (`90 rr 4D` / `90 rr 0D`).
Collector drops and parser errors were zero. The owner confirmed expected
physical arrow response. Evidence:
`pt-arrows-20261031-2254.tar` in the session files directory.

The owner confirmed expected arrow behavior, then requested mouse-driven PT
faders instead of the proposed timeline-button batch (which was not started).
With separate motor-movement readiness approval and hands-clear precautions,
a five-minute passive RX capture observed zero messages and zero collector
drops. The owner confirmed all eight physical faders followed the on-screen PT
movements normally, with hands kept off the faders.
This means no source-side input was observed, not that PT sent no motor output.
It does not decode PT motor commands or prove the device never echoes movement.
Evidence: `pt-mouse-motors-20261031-2301.tar` in the session files directory.

An owner-approved timeline-button capture was stopped on "done" and recorded
one switch press/release pair at column 14, row 6 (`90 06 4E` / `90 06 0E`),
with zero collector drops or parser gaps/errors. The owner confirmed pressing
Return to Zero and PT returning to the start normally. The owner reported not
finding a Go to End button; that proposed action was not qualified
and must not be treated as a verified physical control.
Evidence: `pt-timeline-buttons-20261031-2321.tar` in the session files directory.

The separately approved Rewind/Fast Forward capture ended at its five-minute
safety limit. Four switch messages formed one press/release pair each at
column 14, rows 7 and 8, in the requested order (`90 07 4E` / `90 07 0E`,
then `90 08 4E` / `90 08 0E`). Collector drops and parser gaps/errors were zero.
The owner confirmed pressing Rewind followed by Fast Forward, with PT
responding normally to both.
Evidence: `pt-rewind-ff-20261031-2323.tar` in the session files directory.

The separately approved Play/Stop capture was stopped on "done". Four switch
messages formed one press/release pair each at column 14, row 10 followed by
row 9 (`90 0A 4E` / `90 0A 0E`, then `90 09 4E` / `90 09 0E`), in the
requested Play/Stop order. Collector drops and parser gaps/errors were zero.
The owner confirmed pressing Play followed by Stop, with PT starting and
stopping normally.
Evidence: `pt-play-stop-20261031-2330.tar` in the session files directory.

The separately approved Loop Play toggle capture ended at its five-minute
safety limit. Four switch messages formed two press/release pairs at column 14,
row 3 (`90 03 4E` / `90 03 0E`). Collector drops and parser gaps/errors were
zero. The owner confirmed pressing Loop Play twice, with PT toggling loop
playback on and back off normally. This input-only capture does not establish
outgoing LED bytes.
Evidence: `pt-loop-play-20261031-2333.tar` in the session files directory.

This reference describes the **native Console control-surface protocol**.
It is not the published MIDI Map A/B protocol and is not MCU/HUI.
The complete device also has FireWire register transactions, notifications,
audio/MIDI packet transport, clocking, local analog controls and firmware.
Those layers must not be confused with this surface-personality module.

Evidence levels:

- **HW:** the user observed a physical response or input capture.
- **BIN:** recovered from executable instructions, constructors, data or
  framework implementations; not necessarily exercised on hardware.
- **INFER:** a proposed interpretation, explicitly not established behavior.
- **OPEN:** an unresolved interface, behavior or qualification requirement.

Analyzed, owner-provided files:

| Module | Architecture | SHA-256 |
| --- | --- | --- |
| `003.dll` | Windows x86, little-endian, 32-bit | `5beb5170c25658d357e259b49aa0fb0c7e781d73b86e18a51066308ab581f1c9` |
| `HWC.dll` | Windows x86, little-endian, 32-bit | `7b0b2dbd5a55f9b2a0d7f66f3d1d5ad3eb205f8d4c315c0a30457ebb6d16f2ff` |

**Addresses below are module-qualified virtual addresses. Both modules use
image base `65000000`; an unqualified address is ambiguous.** Some public
framework entry points are export thunks. The existing GUI analysis was read
through MCP; separate headless projects were used for dependency analysis.
No device transmission, driver installation or GUI analysis mutation occurred
during this research pass.

`003.dll` contains hardware-specific serialization, decoding and Pro Tools
personality behavior. `HWC.dll` supplies component state, value conversion,
cache invalidation, listeners, output delivery and host-driven flashing.
Neither DLL should be mistaken for the FireWire kernel driver.

### Coverage

| Surface | What is established | What remains |
| --- | --- | --- |
| Native switch input | Packed row/column/press encoding; extensive physical captures | Uncaptured local input/HPF switches; parser robustness qualification |
| Fader input/output | 10-bit packing, input scaling and motor serializer | Automated safe motor/touch/echo qualification |
| Encoder, jog, shuttle input | Relative delta and shuttle clamping | Acceleration policy and unusual values on hardware |
| Button/indicator output | Serializer, component-class flag behavior, host flashing | Exact physical colors and individual qualification of all addresses |
| Rings | Serializer, four host lookup tables, eight physical IDs | Separate center indicator; pattern interpolation edge cases |
| Meters | Two bitplanes, masks, scale tables, physical IDs/segment order | Physical colors and mixed-plane tests |
| LCD | Fixed seven-byte serializer, two physical rows, clearing; Mac localized extended map located | Physical extended-glyph qualification and behavior during interrupted messages |
| Application modes | Component sets and observed host-action paths | Complete DAW-adapter policy and modifier/action equivalence |
| FireWire/audio/clock | Existing separate backend research and implementation | Remaining audio-cut cause and complete original-driver comparison |
| Firmware/local analog control | Limited hardware observations | Firmware upload, diagnostics, ownership/mode protocol and analog-control command coverage |

This is a substantial control-surface specification, **not a claim that the
whole device protocol or every Pro Tools behavior is solved**.

### Isolated Solo 1 LED state qualification (2026-10-27, build 49)

With music playing, column 0 / row 1 was sent flags 0, 1, 0, 2, 0, 3, 0.
Each nonzero phase lasted five seconds, separated by two-second off intervals.
The owner reported green steady for flag 1 (`90 01 20`), red steady for flag 2
(`90 01 40`), and orange steady for flag 3 (`90 01 60`). Every flag-0 command
(`90 01 00`) extinguished the LED, including the final command. No other LED,
audio interruption or unexpected behavior was reported. All seven commands
drained with zero rejections; physical observations, not queue counters,
establish these colors. This qualifies Solo 1 only, not all component classes
or a firmware flashing bit. No motor, display, ring or meter command was sent.

### Select 1-8 LED state qualification (2026-10-27, build 49)

At the owner's request, all eight Select LEDs were tested together using
columns 0-7 / row 0. Each column received flags 0, 1, 0, 2, 0, 3, 0, with
five-second nonzero phases and two-second off intervals after each batch.
The owner reported all eight matched: flag 1 green steady, flag 2 red steady,
and flag 3 orange steady. All eight extinguished during every off interval
and at the end. No other LED, audio interruption or unexpected behavior was
reported. Messages are `90 00 (column | (flags << 5))`. All 56 commands
drained with zero rejections. This establishes the group response of Select
1-8; it is not an isolated per-address mapping test. No motor, display, ring
or meter command was sent. The raw sender log is retained in session files
as `build49-select-all-led-states-20261027.log`.

**Individual-address follow-up:** after explicit readiness confirmation,
columns 0-7 / row 0 were tested sequentially with flag 1 for two seconds,
then flag 0 and a one-second gap. All eight were initially cleared.
The owner confirmed exactly one green Select LED at a time in physical
order 1 through 8, all off at the end, and no other LEDs or audio
interruption. All 24 commands drained with zero rejections. This establishes
the individual column-to-Select mapping for green/off, rather than only
the preceding group response. Session log:
`build49-select-address-chase-20261027.log`.

### Solo 1-8 group state qualification (2026-10-27, build 49)

Each state was separately approved after a readiness prompt. Columns 0-7 /
row 1 received initial flag 0, the tested flag for five seconds, and final
flag 0, with two-second off intervals. The owner confirmed all eight Solo
LEDs matched: flag 1 green steady, flag 2 red steady, flag 3 orange steady.
All eight extinguished after each test; no other LEDs or audio interruption
were reported. Each test's 24 commands drained with zero rejections.
Messages are `90 01 (column | (flags << 5))`. This extends Solo 1's color
qualification to the group, not isolated per-column addressing. Session logs
are `build49-solo-all-state1-isolated-20261027.log`,
`build49-solo-all-state2-isolated-20261027.log`, and
`build49-solo-all-state3-isolated-20261027.log`.

**Individual-address follow-up:** after separate readiness confirmation,
columns 0-7 / row 1 were tested sequentially with flag 1 for two seconds,
then flag 0 and a one-second gap, following an initial all-off batch.
The owner confirmed exactly one green Solo LED at a time in physical order
1 through 8, all off at the end, and no other LEDs or audio interruption.
All 24 commands drained with zero rejections. This establishes individual
column-to-Solo mapping for green/off. Session log:
`build49-solo-address-chase-20261027.log`.

### Mute 1-8 state trial: phase association unresolved (2026-10-27)

The initial group trial received no observation report. A repeat was started
only after explicit owner readiness confirmation. Columns 0-7 / row 2 each
received flags 0, 1, 0, 2, 0, 3, 0, with five-second nonzero phases and
two-second off intervals. All 56 repeat commands drained without rejection.
The owner saw all eight Mute LEDs illuminate red together twice, with no
other colors or unexpected behavior. Although initial form entries associated
red with states 1 and 2 and darkness with state 3, the owner explicitly
qualified that they could not identify which two phases illuminated.
Therefore no per-flag color/off mapping is established by this trial, nor is
the final physical off state confirmed. The final off command drained.
Resolve with separately observed, individually acknowledged states rather
than another timed three-state sequence. The repeat log is retained as
`build49-mute-all-led-states-repeat-20261027.log`. Ask for readiness before
every subsequent hardware test; no new output is authorized by this record.

**Isolated state-1 follow-up:** after a separate readiness confirmation, all
eight Mute columns received flag 0, then flag 1 for five seconds, then flag 0.
The owner confirmed all eight Mute LEDs lit red steadily and all were off
afterward, with no other LEDs or audio interruption. Thus flag 1
(`90 02 (column | 20)`, hexadecimal) is hardware-confirmed red for the group,
and flag 0 cleared it. Flags 2 and 3 remain unresolved. All 24 commands
drained with zero rejections; the session log is
`build49-mute-all-state1-isolated-20261027.log`.

**Isolated states 2 and 3 follow-up:** each was separately approved and tested
with the same initial-off, five-second-state, final-off sequence. The owner
reported no LEDs lit for flag 2 (`90 02 (column | 40)`, hexadecimal).
For flag 3 (`90 02 (column | 60)`), all eight Mute LEDs lit red steadily and
all extinguished afterward. No other LED response or audio interruption was
reported in either trial. Each trial's 24 commands drained with zero
rejections. Logs are `build49-mute-all-state2-isolated-20261027.log` and
`build49-mute-all-state3-isolated-20261027.log` in session files.
Together with the state-1 follow-up, the observed group truth table is
flags 0/2 dark, flags 1/3 red steady. This resolves the earlier phase
ambiguity: two red phases correspond to flags 1 and 3, not 1 and 2.
This does not establish a second Mute color, firmware flashing, or isolated
per-column addressing.

**Individual-address follow-up:** after separate readiness confirmation,
columns 0-7 / row 2 were tested sequentially with flag 1 for two seconds,
then flag 0 and a one-second gap, following an initial all-off batch.
The owner confirmed exactly one red Mute LED at a time in physical order
1 through 8, all off at the end, and no other LEDs or audio interruption.
All 24 commands drained with zero rejections. This establishes individual
column-to-Mute mapping for red/off. Session log:
`build49-mute-address-chase-20261027.log`.

### Console View LED addresses (2026-10-27, build 49)

After explicit readiness confirmation, column 10 (hexadecimal A), rows 0,
1 and 2 were initially cleared and tested individually in order with flag 1
for three seconds, followed by flag 0 and a one-second gap. The owner
confirmed Pan, Send and Insert respectively, each green steady, each
extinguished by its off command, with no extra LEDs or audio interruption.
All nine commands drained with zero rejections. This establishes these
individual output addresses for flag 1/0, not flags 2/3 or firmware flashing.
Messages are `90 row 2A` (green) and `90 row 0A` (off). Session log:
`build49-console-view-led-addresses-20261027.log`.

**State-bit follow-up:** flags 2 and 3 were tested as separate three-LED
batches, each after explicit readiness confirmation, using initial flag 0,
five seconds at the tested flag, and final flag 0. For flag 2 the owner
reported none lit; for flag 3 all three lit green steadily and extinguished
afterward. No extra LEDs or audio interruption were reported. Each batch's
nine commands drained with zero rejections. Thus the observed group state
table is flags 0/2 dark, flags 1/3 green steady. Logs:
`build49-console-view-state2-20261027.log` and
`build49-console-view-state3-20261027.log` in session files.

### Position A-E LED addresses (2026-10-27, build 49)

After explicit readiness confirmation, column 10 (hexadecimal A), rows 3-7
were initially cleared and tested individually with flag 1 for three seconds,
then flag 0 and a one-second gap. The owner confirmed exactly one Position
LED at a time in order A through E, each green steady, each extinguished,
all off at the end, and no extra LEDs or audio interruption. All 15 commands
drained with zero rejections. This qualifies the individual addresses for
flag 1/0 only; flags 2/3 remain untested in this follow-up. Messages are
`90 row 2A` (green) and `90 row 0A` (off). Session log:
`build49-position-led-addresses-20261027.log`.

**State-bit follow-up:** flags 2 and 3 were tested in separate five-LED
batches, each after explicit readiness confirmation, using initial flag 0,
five seconds at the tested flag, and final flag 0. The owner reported no LEDs
lit for flag 2; all five Position LEDs lit green steadily for flag 3 and
were off afterward. Neither trial produced extra LEDs or an audio interruption.
Each batch's 15 commands drained with zero rejections. The observed group
state table is flags 0/2 dark, flags 1/3 green steady. Session logs:
`build49-position-state2-20261027.log` and
`build49-position-state3-20261027.log`.

### Channel View individual LED addresses (2026-10-27, build 49)

The October 22 group on/off trial already covered these four indicators.
This follow-up closes only the individual-address gap. After explicit readiness
confirmation, column 11 (hexadecimal B), rows 0-3 were initially cleared,
then tested individually with flag 1 for three seconds, followed by flag 0
and a one-second gap. The owner confirmed exactly one LED in order EQ,
Dynamics, Insert, Pan/Send, each green steady, each extinguished, all off at
the end, with no extra LEDs or audio interruption. All 12 commands drained
with zero rejections. Messages are `90 row 2B` (green) and `90 row 0B`
(off). Flags 2/3 are not established by this trial. Session log:
`build49-channel-view-led-addresses-20261027.log`.

**State-bit follow-up:** flags 2 and 3 were tested in separate four-LED
batches, each after explicit readiness confirmation, using initial flag 0,
five seconds at the tested flag, and final flag 0. The owner reported no LEDs
lit for flag 2; all four lit green steadily for flag 3 and extinguished
afterward. No extra LEDs, fader movement or audio interruption were reported.
Each batch's 12 commands drained with zero rejections and zero pending bytes;
the cumulative contention-skip counter remained at 1. The observed group
state table is flags 0/2 dark, flags 1/3 green steady. Session logs:
`build49-channel-view-state2-20261027.log` and
`build49-channel-view-state3-20261027.log`.

### Automation indicator addresses (2026-10-27, build 49)

The October 22 trial established group on/off behavior. After a separate
readiness confirmation, this individual chase initially cleared column 10
(hexadecimal A), rows 13-19 (hexadecimal D-13), then tested flag 1 for three
seconds per address, followed by flag 0 and a one-second gap. The owner
confirmed exactly one LED in order Input, Write, Read, Touch, Off, Latch,
Suspend. Input, Read, Off and Suspend were green; Write, Touch and Latch
were red. Each extinguished and all were off at the end, with no extra
LEDs, fader movement or audio interruption reported. The owner subsequently
confirmed all were steady. All 21 commands drained with
zero rejections. This establishes individual flag-1/0 addressing and observed
colors, not flags 2/3 or a DAW automation-mode change. Session log:
`build49-automation-led-addresses-20261027.log`.

**State-bit follow-up:** flags 2 and 3 were tested in separate seven-LED
batches, each after explicit readiness confirmation, using initial flag 0,
five seconds at the tested flag, and final flag 0. For flag 2 the owner
reported none lit. For flag 3 all seven lit steadily in their previously
observed colors: Input, Read, Off and Suspend green; Write, Touch and Latch
red. All were off afterward, with no extra LEDs, fader movement or audio
interruption reported. Each batch's 21 commands drained with zero rejections
and zero pending bytes; the cumulative contention-skip counter remained at 1.
The observed group state table is flags 0/2 dark, flags 1/3 on in the
listed colors. This does not establish a DAW automation-mode change.
Session logs: `build49-automation-state2-20261027.log` and
`build49-automation-state3-20261027.log`.

### Flip/Mstr Faders/Bank/Nudge/Zoom addresses (2026-10-27, build 49)

The October 22 trial established group on/off behavior. After explicit
readiness confirmation, column 13 (hexadecimal D), rows 0-4 were initially
cleared, then tested individually with flag 1 for three seconds, followed
by flag 0 and a one-second gap. The owner confirmed exactly one LED in order
Flip, Mstr Faders, Bank, Nudge, Zoom, all green steady, each extinguished,
all off at the end, and no extra LEDs, fader movement or audio interruption.
All 15 commands drained with zero rejections. The final cumulative queue
status reported one contention skip and zero pending bytes; physical
observations confirmed the sequence. Flags 2/3 are not established here.
Session log: `build49-fader-global-led-addresses-20261027.log`.

**State-bit follow-up:** flags 2 and 3 were tested in separate five-LED
batches, each after explicit readiness confirmation, using initial flag 0,
five seconds at the tested flag, and final flag 0. For flag 2 the owner
reported none lit; for flag 3 all five lit green steadily and were off
afterward. No extra LEDs, fader movement or audio interruption were reported.
Each batch's 15 commands drained with zero rejections and zero pending bytes;
the cumulative contention-skip counter remained at 1. The observed group
state table is flags 0/2 dark, flags 1/3 green steady. Session logs:
`build49-fader-global-state2-20261027.log` and
`build49-fader-global-state3-20261027.log`.

### Channel View navigation LED addresses (2026-10-27, build 49)

The October 22 trial covered these indicators in a larger group. After
explicit readiness confirmation, column 11 (hexadecimal B), rows 4-8 were
initially cleared, then tested individually with flag 1 for three seconds,
followed by flag 0 and a one-second gap. The owner confirmed exactly one LED
in order Page Left, Page Right, Master Bypass, ESC, Display Mode, all green
steady, each extinguished, all off at the end, and no extra LEDs, fader
movement or audio interruption. All 15 commands drained with zero rejections.
The cumulative contention-skip counter remained at 1, unchanged from the
preceding test, with zero pending bytes. Flags 2/3 are not established here.
Session log: `build49-channel-nav-led-addresses-20261027.log`.

**State-bit follow-up:** flags 2 and 3 were tested in separate five-LED
batches, each after explicit readiness confirmation, using initial flag 0,
five seconds at the tested flag, and final flag 0. For flag 2 the owner
reported none lit; for flag 3 all five lit green steadily and were off
afterward. No extra LEDs, fader movement or audio interruption were reported.
Each batch's 15 commands drained with zero rejections and zero pending bytes;
the cumulative contention-skip counter remained at 1. The observed group
state table is flags 0/2 dark, flags 1/3 green steady. Session logs:
`build49-channel-nav-state2-20261027.log` and
`build49-channel-nav-state3-20261027.log`.

### Enter/Undo/Save/Rec Arm LED addresses (2026-10-27, build 49)

After explicit readiness confirmation, column 12 (hexadecimal C), rows
0, 1, 2 and 5 were initially cleared, then tested individually with flag 1
for three seconds, followed by flag 0 and a one-second gap. The owner
confirmed exactly one LED in order Enter, Undo, Save, Rec Arm. Enter and
Undo were green; Save and Rec Arm were red. Each extinguished and all were
off at the end, with no extra LEDs, fader movement or audio interruption.
Steady/flashing behavior was not explicitly specified in the response.
All 12 commands drained with zero rejections and zero pending bytes;
the cumulative contention-skip counter remained at 1. This establishes
flag-1/0 addressing and observed colors, not flags 2/3 or host actions.
Session log: `build49-edit-section-led-addresses-20261027.log`.

**State-bit follow-up:** flags 2 and 3 were tested in separate four-LED
batches, each after explicit readiness confirmation, using initial flag 0,
five seconds at the tested flag, and final flag 0. For flag 2 the owner
reported none lit; for flag 3 all four lit steadily in their previously
observed colors: Enter and Undo green, Save and Rec Arm red. All were off
afterward, with no extra LEDs, fader movement or audio interruption reported.
Each batch's 12 commands drained with zero rejections and zero pending bytes;
the cumulative contention-skip counter remained at 1. The observed group
state table is flags 0/2 dark, flags 1/3 on in the listed colors; steady
behavior is explicitly confirmed for flag 3, not retrospectively for flag 1.
Session logs: `build49-edit-section-state2-20261027.log` and
`build49-edit-section-state3-20261027.log`.

### Window/transport-option LED addresses (2026-10-27, build 49)

After explicit readiness confirmation, column 14 (hexadecimal E), rows
0, 1, 2, 3, 4, 5 and 12 (hexadecimal C) were initially cleared, then
tested individually with flag 1 for three seconds, followed by flag 0 and
a one-second gap. The owner confirmed exactly one LED in order Plug-in,
Mix, Edit, Loop Play, Loop Rec, QuickPunch, Mem Loc. Plug-in, Mix, Edit
and Loop Play were green; Loop Rec, QuickPunch and Mem Loc were red.
All were steady, each extinguished, and all were off at the end, with no
extra LEDs, fader movement or audio interruption. All 21 commands drained
with zero rejections and zero pending bytes; the cumulative contention-skip
counter remained at 1. This establishes flag-1/0 addressing and colors,
not flags 2/3 or host transport/recording actions. Session log:
`build49-window-transport-led-addresses-20261027.log`.

**State-bit follow-up:** flags 2 and 3 were tested in separate seven-LED
batches, each after explicit readiness confirmation, using initial flag 0,
five seconds at the tested flag, and final flag 0. For flag 2 the owner
reported none lit. For flag 3 all seven lit steadily: Loop Rec and QuickPunch
red, all others green, including Mem Loc. All were off afterward, with no
extra LEDs, fader movement or audio interruption reported. Each batch's
21 commands drained with zero rejections and zero pending bytes; the
cumulative contention-skip counter remained at 1. Session logs:
`build49-window-transport-state2-20261027.log` and
`build49-window-transport-state3-20261027.log`.

**Mem Loc color discrepancy resolved by isolated follow-up:** the initial
flag-1 chase was reported red, whereas the flag-3 group trial was reported
green. Separate isolated flag-1 and flag-3 tests, each after explicit
readiness confirmation, used initial flag 0, five seconds at the tested
flag, and final flag 0. For both, the owner confirmed only Mem Loc lit,
green steady, and extinguished afterward, with no extra LEDs, fader movement
or audio interruption. Each trial's three commands drained with zero
rejections and zero pending bytes; the cumulative contention-skip counter
remained at 1. Use green steady for both flags 1 and 3; the earlier red
report is retained above as historical evidence, not the current qualified
color. Logs: `build49-memloc-state1-isolated-20261027.log` and
`build49-memloc-state3-isolated-20261027.log`.

### Utility-section LED addresses (2026-10-27, build 49)

After explicit readiness confirmation, column 13 (hexadecimal D), rows
9-13 (hexadecimal 9-D) were initially cleared, then tested individually
with flag 1 for three seconds, followed by flag 0 and a one-second gap.
The owner confirmed exactly one LED in order Utility, MIDI Edit, MIDI
Recall, Fader Mute, Focus, all green steady, each extinguished and all off
at the end. No extra LEDs, fader movement or audio interruption were
reported. All 15 commands drained with zero rejections and zero pending
bytes; the cumulative contention-skip counter remained at 1. This establishes
flag-1/0 addressing and colors, not flags 2/3 or device/DAW mode changes.
Session log: `build49-utility-led-addresses-20261027.log`.

The later [Mac personality investigation](MAC_PERSONALITY_RESEARCH.md)
cross-checks native serializers/decoders, locates the locale-dependent
83-entry extended LCD mapping in the complete Mac controller bundle, and
compares its companion firmware resources with the Windows images. Those
findings do not change the hardware qualification limits above.
The [Mac host follow-up](MAC_HOST_RESEARCH.md) traces the corresponding host
callbacks into DAE logical port 7 or named CoreMIDI control endpoints.
Those are distinct routing namespaces, not evidence for a new wire slot.
It also distinguishes host transport actions from ownership/keepalive messages.
Build 48 exposes the separately recovered DAE family-`00` system display as
an explicit experimental probe; see the
[candidate/test plan](README.md#build-48-host-informed-candidate-prepared-not-activated).
Native personality family-`02` LCD serialization remains unchanged.

## 2. Layering and routing

The native message bytes travel over the console/control MIDI stream. Existing
ASFW transport packs one or two bytes per control word in audio slot zero;
physical MIDI ports are distinct routes. For transport, register definitions,
clock/rate handling and notification ownership see the
[backend README](README.md), [register map](Digi003Registers.hpp),
[device control](Digi003DeviceControl.hpp) and
[console transmit transport](../../Wire/Digi003/Digi003ConsoleTransmit.hpp).
These are prior project findings, not new deductions from `003.dll`.

The current native typed sender uses the control route. Delivery currently
depends on the audio stream running. Queue acceptance is not visible-device
success. A driver queue clear does not clear hardware indicators.

Do not treat the separately named Mac `AsyncMidiControl` endpoint, or the
Windows-only logical-port-6 asynchronous exception, as proof that ordinary
Mac surface feedback is asynchronous register traffic. The recovered Mac
DAE logical-port-7 and CoreMIDI endpoint are distinct host routes. The
CoreMIDI-to-kernel path drains mapped MIDI queues into the driver's stream-7
isochronous metadata; the lower transport used by the DAE path is not proven
to be identical. The exact use of `AsyncMidiControl` remains unresolved.
See the [Mac host route](MAC_HOST_RESEARCH.md#3-separate-directadhoc-midi-handling)
and [user-space bridge evidence](USERSPACE_BRIDGE_RESEARCH.md).

The software stack recovered from the binaries is:

1. Incoming MIDI packet/stream parser.
2. Native switch, fader or rotary message decoder.
3. Component-ID lookup and current interpreter/listener dispatch.
4. Host actions and state updates.
5. Cached component state and synchronization.
6. Native serializer and host output callback.
7. Separate underlying MIDI/FireWire transport.

Host tokens, window commands, plugin pages and controller mode numbers are
not additional hardware wire messages merely because they appear in this DLL.

## 3. Component identifiers and resource inventory

The internal component ID is two 16-bit fields: low word `column`, high word
`row/type`. Their meaning depends on the message family. Switch input stores
the decoded fields at message offsets `+6` and `+8`; component objects use
`+8` and `+10`.

`003.dll:6507B434` holds the resource-set count, eight.
The table at `003.dll:6507B438` contains eight-byte records:
`uint16 setID`, `uint16 entryCount`, `uint32 entryPointer`.
Each pointed-to entry is six bytes:
`uint16 componentClass`, `uint16 column`, `uint16 row`.
`HWC.dll:650044FD` consumes these entries in six-byte strides and calls the
native factory `003.dll:6500CB90`.

### Factory classes

| Code | Native class | Function |
| --- | --- | --- |
| 0 | `TKessel_Switch` | Switch with ordinary LED output path |
| 1 | `TKessel_RedGreenSwitch` | Switch with two-drive/color selection |
| 2 | `TKessel_Led` | Ordinary indicator |
| 3 | `TKessel_Fader` | Motor fader |
| 4 | `TKessel_Rotary` | Channel encoder/ring |
| 5 | `TKessel_LedMeter` | Vertical meter |
| 6 | `TKessel_Scribble` | Display cell |
| 7 | `TKessel_JogWheel` | Jog or shuttle rotary object, distinguished by ID |
| 8 | `TKessel_ShuttleWheel` | Additional factory case; not used in these 79 templates |
| 9 | `TKessel_RedGreenLed` | Two-drive/color indicator |

Class membership is **not proof of a physical LED**. In particular, Default,
the four modifiers, RTZ, Rew, FF, Stop, Play and Record have no LEDs according
to the user's physical inventory. Local MIDI Map buttons may also have a
software component without producing native input events.

### All eight resource sets

There are **79 templates**, not 79 unique physical controls. Channel-relative
templates are instantiated/reused per channel and mode.

| Set | Pointer | Count | Entries, in resource order |
| --- | --- | --- | --- |
| 0 | `003.dll:6507B250` | 4 | `(1,0,1)`, `(0,0,2)`, `(3,0,3)`, `(5,0,5)` |
| 1 | `003.dll:6507B268` | 7 | `(1,0,0)`, `(4,0,4)`, `(6,0,6)`, `(6,0,7)`, `(3,0,3)`, `(0,0,2)`, `(1,0,1)` |
| 2 | `003.dll:6507B298` | 20 | Class 0, column A, rows `00..07,0C..12`; class 1 at `(A,13)`; class 0, column A, rows `08..0B` |
| 3 | `003.dll:6507B310` | 8 | Class 0, column B, rows `00..07` |
| 4 | `003.dll:6507B340` | 16 | Class 0 at `(C,00..06)`; class 9 at `(C,07..09)`; class 0 at `(B,08)` and `(D,09..0D)` |
| 5 | `003.dll:6507B3A0` | 9 | Class 0, column D, rows `00,01,02,03,04,07,08,05,06` |
| 6 | `003.dll:6507B3D8` | 11 | Class 0 at `(E,03..0B)`; class 7 at `(E,0D)` and `(E,0E)` |
| 7 | `003.dll:6507B41C` | 4 | Class 0, column E, rows `00,01,02,0C` |

Triples in sets 0/1 are `(class,column,row)`; other pairs are `(column,row)`.
Numbers in address lists are hexadecimal.

The root creates channel strips 0-7, FaderGlobal, ChannelView, Utility,
BankZoom, WinMgmt, Transport and PluginSection
(`003.dll:65009CA0`). Window and plugin sections both reference resource
set 7; this does not establish separate duplicate physical buttons.
Channel-relative component creation is handled by the framework, rather than
requiring sixteen independent sets of guessed addresses.

### Physical switch address map

The following is the native **input** map from prior physical captures,
corroborated where represented by the resource records:

| Column | Rows and controls |
| --- | --- |
| `0..7` | `0` Select, `1` Solo, `2` Mute, `3` fader touch; column = channel minus one |
| `A` | `0` Pan, `1` Send, `2` Insert; `3..7` Position A-E; `8` Shift, `9` Opt/Alt, `A` Ctrl/Win, `B` Cmd/Ctrl; `C` Default, `D` Input, `E` Write, `F` Read, `10` Touch, `11` Off, `12` Latch, `13` Suspend |
| `B` | `0` EQ, `1` Dynamics, `2` Insert, `3` Pan/Send; `4` Page left, `5` Page right, `6` Master Bypass, `7` ESC, `8` Display Mode |
| `C` | `0` Enter, `1` Undo, `2` Save, `5` Rec Arm, `6` Meter |
| `D` | `0` Flip, `1` Mstr Faders, `2` Bank, `3` Nudge, `4` Zoom, `5` Left, `6` Right, `7` Up, `8` Down, `9` Utility, `A` MIDI Edit, `B` MIDI Recall, `C` Fader Mute, `D` Focus |
| `E` | `0` Plug-in window, `1` Mix window, `2` Edit window, `3` Loop Play, `4` Loop Rec, `5` QuickPunch, `6` RTZ, `7` Rew, `8` FF, `9` Stop, `A` Play, `B` Record, `C` Mem Loc |
| `F` | Local input/monitor controls: Mic/DI and HPF pairs at `0..7`; monitor Mute, Mono, Alt CR, Aux In, 3/4-to-HP2, Aux In-to-7/8 at `A..F` |

Not every channel/local switch was individually captured. The detailed
[capture history](README.md#full-surface-input-map-2026-10-22-per-button-confirmed-trials)
records those limits. No column-F entries occur in the eight personality
resource sets. Do not infer remote analog-control capability from local
notification bytes or indicator writes.

## 4. Incoming messages

### 4.1 Switches and fader touch

Wire form:

```text
90 row stateAndColumn
row     = byte1 & 0x1F
column  = byte2 & 0x1F
pressed = (byte2 & 0x40) != 0
```

Evidence: `003.dll:65014CC0`, called by `003.dll:65015500`.
The decoder uses **five** column bits; the LED serializer uses only four.
The observed panel columns are 0-7 and A-F. Do not reinterpret the low bits
as MIDI note velocity.

**Critical parser requirement:** `90 03 00` is channel-1 fader-touch release.
A MIDI Note On with zero final byte must still be delivered to this native
decoder. The original packet wrapper at `003.dll:65015060` fast-dispatches
complete Note On packets with the expected metadata. Its generic stream
parser otherwise has MIDI zero-velocity conversion enabled
(`003.dll:65038050`). A replacement must not lose native column-zero releases
by applying generic MIDI Note Off normalization.

The wire press bit is `0x40`; the ordinary **output** LED-on bit is `0x20`.
Echoing an incoming button packet is not a correct universal LED response.

### 4.2 Fader position

Wire form:

```text
B0 cc vv
channel = cc & 7
p10     = ((vv & 0x7F) << 3) | ((cc >> 3) & 7)
```

The controller handler classifies `(cc >> 5) & 3` values 0 or 1 as faders
(`003.dll:650155B0`); these are native packed position bits, not ordinary
MIDI CC assignments.

The hardware resolution is ten bits: `0..1023` (HW on swept channels).
The original input path normalizes to fourteen bits, then to its signed
host-control range:

```text
m14 = truncate((p10 / 1023.0) * 16383.0)
ext = 0x3FFFFFFF                    when m14 == 0x3FFF
ext = (m14 - 0x2000) * 0x20000      otherwise
```

Evidence: `003.dll:65014D00`, instructions at `65014D2F..65014D50`,
double constants at `003.dll:65060440` (16383) and `65060450` (1023),
and `HWC.dll:650041E7`.
The x87 division and multiplication are absent from the initial decompiler
expression: use the instructions and constants, not that simplified listing.
The conversion helper at `003.dll:6504B7E0` has a `CVTTSD2SI` path and an
x87 integer-conversion/correction path, consistent with truncation rather
than nearest-integer rounding.
Preserving raw `p10` avoids unnecessary scaling in a new adapter.
The signed `ext` range is `-0x40000000..0x3FFFFFFF`; this is host control-value
scaling, not an audio-sample amplitude or evidence of an audio gain stage.

### 4.3 Channel encoders, jog and shuttle

For controller family `(cc >> 5) & 3 == 2`, `003.dll:65014D80` decodes:

| Observed controller | Meaning | Decoded value |
| --- | --- | --- |
| `40+n`, n=0..7 | Encoder n+1 | `vv - 0x40` |
| `4E` | Jog wheel | `vv - 0x40` |
| `5E` | Shuttle ring | `clamp(vv - 8, -7, 7)` |

Thus `41` is +1 and `3F` is -1 for encoder/jog input (HW).
Shuttle reports absolute `0..15`, centered at 8 (HW); the original host
decoder maps both wire values 0 and 1 to -7 (BIN).

The decoder uses `cc & 0x0F` for the component and distinguishes jog/shuttle
with bit `0x10` when that component is E. Do not treat unobserved aliases in
this bit layout as additional physical controls.

## 5. Outgoing messages

The five concrete `TKessel_App2HWC...Message` classes account for the recovered
surface output families. They emit fixed three-, seven- or fifteen-byte
messages. There is no checksum or request/response identifier in these forms.
The observed `F0 13 02` prefix is a binary fact, not a claim about a registered
manufacturer ID or permission to send firmware commands.

### 5.1 Button and ordinary indicator output

Evidence: `003.dll:65014E20`, constructor `003.dll:650078B0`.

```text
90 (row & 0x1F) ((column & 0x0F) + 0x20*a + 0x40*b)
```

The two booleans are **not universal steady/blink selectors**.
The component class determines their use:

| Class/path | Flag `a` | Flag `b` |
| --- | --- | --- |
| Plain LED / Switch (`65007DD0`, `65007E80`) | Requested on/off | 0 |
| RedGreenSwitch, property 0 (`65008010`) | 0 | Requested on/off |
| RedGreenSwitch, property 1 | Requested on/off | 0 |
| RedGreenSwitch, property 2 | Requested on/off | Requested on/off |

All addresses in that table are in `003.dll`. The selected property is
cached at component offset `+0x24`. The `RedGreenLed` path at
`003.dll:65007F30` is different: it sends requested on/off in `a`, and sets
`b=1` for property values 0 or 2, otherwise zero. Preserve that distinction;
do not derive a universal two-color off operation from a single class.
The physical color corresponding to each drive remains OPEN.

**Flashing is host-driven:** `HWC.dll:65002FDB` starts Flash;
`HWC.dll:650011D1` changes the state on flash-phase updates;
`HWC.dll:6500400C` handles quick flash. Cached changes are emitted through
`HWC.dll:65004E3F`. These routines are evidence for periodic host updates,
not a recovered firmware blink opcode. The exact cadence is supplied by the
host; it is not established as a device timing requirement here.

Examples already backed by physical tests include Mute on/off
`90 02 (20|channel)` / `90 02 channel`. Existing grouped LED probes do not
individually qualify every address or both colors. See the
[LED evidence table](README.md) before enabling live feedback.

### 5.2 Motor faders

Evidence: `003.dll:65014E80`; sender override `003.dll:65008100`.

For a desired ten-bit motor position `p10`:

```text
B0 (((p10 & 7) << 3) | channel) ((p10 >> 3) & 0x7F)
```

The original serializer obtains `m14` from the host value, discards its low
four bits, then packs those ten bits:

```text
m14 = 0x3FFF                       when ext == 0x3FFFFFFF
m14 = (ext >> 17) + 0x2000         otherwise
p10 = m14 >> 4
```

The conversion is in `HWC.dll:65004BF1`; arithmetic shifts and masks were
cross-checked in the native serializer instructions.
Three illustrative vectors for channel 1 are:
`p10=0 -> B0 00 00`, `p10=512 -> B0 00 40`,
`p10=1023 -> B0 38 7F`.
**These are motor commands, not LED probes. No new motor tests were sent.**

The message object receives an additional argument, but the three-byte wire
serializer does not encode a distinct touch-suppression flag.
Host fader caching is in `HWC.dll:650029E6`; ClearCache at
`HWC.dll:65003F21` forces the next synchronization. Touch-aware automation,
echo suppression and safe motor ownership must be implemented above the
serializer and qualified physically.

### 5.3 Encoder-ring bitmap

Evidence: `003.dll:65014EE0`, sender `003.dll:650084C0`.

```text
F0 13 02 00 A B F7
A = ((bitmap >> 4) & 0x78) | channel
B = bitmap & 0x7F
```

Use channel 0-7 and bitmap 0-0x7FF. Eight physical rings were tested
left-to-right (HW); zero clears each ring (HW). On encoder 1, individual
bits `0x400..0x001` move left-to-right (HW).
A separate center indicator is not established by these eleven ring bits.

The original constructor installs these **host-side** lookup modes:

| Index | Native table | Bitmap entries, hex |
| --- | --- | --- |
| 0 | `003.dll:6505F8F0` | `400 600 700 780 7C0 7E0 7F0 7F8 7FC 7FE 7FF` |
| 1 | `003.dll:6505F91C` | `400 200 100 080 040 020 010 008 004 002 001` |
| 2 | `003.dll:6505F948` | `7E0 3E0 1E0 0E0 060 020 030 038 03C 03E 03F` |
| 3 | `003.dll:6505F974` | `020 070 0F8 1FC 3FE 7FF` |

`HWC.dll:650026FD` selects/interpolates a table entry from bounded host
values, supports inversion, uses zero for offline controls, and sends only
on change or cache invalidation. The mode index is not a firmware mode byte:
the transmitted message contains the final bitmap. Descriptions such as
moving dot or center-out fill describe patterns, not recovered product names.

### 5.4 Vertical meters: two five-bit planes

Evidence: `003.dll:65014FE0`, constructor `65007CC0`,
sender `65008760`; all three addresses in `003.dll`.

For already-masked plane values `planeA` and `planeB`, each 0-31:

```text
F0 13 02 10 A B F7
A = ((planeA & 0x1C) << 2) | (channel & 0x0F)
B = ((planeA & 3) << 5) | (planeB & 0x1F)
```

The pointer chain resolves the initial ambiguous "state" interpretation:

| Object | Offset | Recovered role |
| --- | --- | --- |
| Native meter message | `+0x10` | Pointer to logical lit-segment bits |
| Native meter message | `+0x14` | Pointer to plane-A mask |
| Native meter message | `+0x18` | Pointer to plane-B mask |
| Meter component | `+0x25C` | Logical lit bits for meter 0 |
| Meter component | `+0x3DC` | Property 1 / plane-A mask for meter 0 |
| Meter component | `+0x49C` | Property 2 / plane-B mask for meter 0 |

Thus `planeA = litBits & maskA`, `planeB = litBits & maskB`.
`HWC.dll:65004F2A` sets lit bits; `HWC.dll:65004F8E` sets properties.
The two planes may overlap. They are not established as independent named
automation/blink flags. **INFER:** they likely select segment colors/drives.
Physical A-only, B-only and combined colors still need testing.
The current CLI calls plane A `STATE` and plane B `SEGMENTS` for historical
reasons; those parameters take the final planes, not the shared lit mask.

Hardware tests with A=0 confirmed B-plane bits:

| Bit | Physical ladder label |
| --- | --- |
| `01` | -42 |
| `02` | Rd / -12 |
| `04` | Lch / -6 |
| `08` | Tch / -3 |
| `10` | Wrt / 0 |

Channels 0-7 map left-to-right to physical channels 1-8 (HW).
The serializer allows IDs 8-15, but those are not qualified.

The normal fader personality uses plane masks `0x0F` and `0x18`
(`003.dll:6507B000`, `6507B004`). In its alternate meter display state
`controller+0x706 == 2`, it uses `0x03` and `0x1C`
(`003.dll:6507B010`, `6507B014`).
The switch is implemented at `003.dll:65017EC0`.

The original meter-scale constructor at `003.dll:65008570` supplies:

- Four descending dB thresholds: `-3, -6, -12, -42`
  at `003.dll:6505F9A0`.
- Cumulative bits `0,1,3,7,F` at `003.dll:6505F98C`.
- Peak-position bits `0,1,2,4,8` at `003.dll:6505F9C0`.
- Additional clip bit `0x10`, and a host-side decay option.

`HWC.dll:65005510` combines sample and peak indications and applies clip;
`HWC.dll:650056CD` sends only when dirty.
In alternate display state, `003.dll:65017C70` selects single lit bits
from the host track's virtual method at slot offset `0x54`: return values
`1,2,3,4` select `0x02,0x08,0x04,0x10` respectively; other values select zero.
Missing tracks and explicit suppression conditions also select zero.
This reuses the same serializer rather than introducing a different wire family.
Do not infer the precise enum names or decay time solely from numeric cases.

### 5.5 LCD/scribble cells

Evidence: `003.dll:65014F30`; text preparation `003.dll:65008DA0`.

```text
F0 13 02 40 address 7F highBits d0 d1 d2 d3 d4 d5 d6 F7
di       = source[i] & 0x7F
highBits = sum(((source[i] >> 7) & 1) << (6-i), i=0..6)
```

The address is the low component nibble plus zero when the component's
second word is 6, otherwise plus `0x10`.
Physical tests establish:

- Addresses `0..7`: upper-row channels 1-8.
- Addresses `16..23`: lower-row channels 1-8.
- Seven ASCII spaces clear a tested cell.
- Seven ASCII characters display correctly on all sixteen tested cells.

Other addresses are OPEN. The `7F` field is constant in this serializer;
it is not a variable message length or decoded acknowledgment.
The original serializer pads after its supplied index using `i > field`;
that is not an ordinary byte count. The new implementation deliberately
uses exactly seven source bytes to avoid this ambiguity.

Text preparation passes ASCII `20..7E`, substitutes `?` for unsupported
single-byte characters, and consults a localized character map for multibyte
input. That map is constructed at `003.dll:65012C90`.
High-bit packing is established, but full Unicode or an arbitrary extended
character-set mapping is not. Porting the seven-byte format is distinct from
reimplementing the original localization resources.
The later [Mac personality trace](MAC_PERSONALITY_RESEARCH.md) locates those
resources in the complete controller bundle: the Japanese localization has
83 distinct character entries for codes `80..D2`, while the corresponding
keys in the other supplied locales are placeholders. This narrows the map
question without establishing arbitrary Unicode support or physical glyph
appearance.
The component factory also special-cases low component ID 7 with a width
argument of 6 rather than 7. Its framework width convention is not established
here; it does not override the fixed seven-byte wire format or the successful
seven-character hardware tests.

## 6. Parsing, lifecycle and synchronization

### Stream parsing

`003.dll:65037AA0` maintains MIDI running status and partial-message state.
It assembles channel messages, dispatches realtime bytes separately and
terminates SysEx at F7; its SysEx accumulator is bounded around 256 bytes.
Native Note On and Controller overrides are `003.dll:65015500` and
`650155B0`. The SysEx input hook at `003.dll:65012400` returns false.
No native SysEx acknowledgment/response protocol was recovered through it.
This is not proof that firmware never supports other SysEx.

A replacement should:

1. Reassemble messages across FireWire/control-word boundaries.
2. Preserve native zero-valued switch releases.
3. Keep realtime bytes from corrupting an in-progress message.
4. Validate data-byte ranges and bounded SysEx sizes.
5. Reset partial parsing on capture discontinuity.
6. Dispatch by message family and component ID, not status channel alone.

### Initialization and reconnect

`003.dll:65009C00` initializes the personality resources, then enters
`HWC.dll:65001B3B`. That routine installs the MIDI output callback, initializes
component resources/interpreters and host listeners, synchronizes components,
and requests host application state.
The native MIDI manager is created by `003.dll:650124C0`.

`HWC.dll:65002180` requests a component synchronization when the controller
comes online. `HWC.dll:65003CCE` supports forced cache clearing and clearing
unused components. LED, fader, rotary, meter and scribble components each
maintain their own dirty/cache state.

No separate magic hardware-unlock, watchdog heartbeat, ownership handshake,
firmware reset or firmware-update command was established by these paths.
Do not manufacture one from host initialization callbacks.

For a new backend, a reconnect should invalidate software feedback caches and
schedule a bounded repaint of known state. It should not blindly replay
motors while touched or transmit an abandoned partial SysEx suffix.
This is a **recommended design**, not a decoded original bus-reset contract.

### Output batching

`HWC.dll:650040BB` serializes MIDI messages and hands them to a host callback
with metadata. `HWC.dll:650052E5`, `65005524` and `65004A43` implement a
separate approximately 1024-byte software batch accumulator.
Batching is a host transport mechanism, not a new wire framing/checksum.
The existing ASFW queue has different bounds; do not copy the legacy buffer
logic or assume its batch size is a hardware requirement.

### Touch, flash phases and idle work

`HWC.dll:65001F5A` processes touch-release checks, normal/quick flash-phase
changes and pending state work. `HWC.dll:65005790` invokes active interpreter
idle handlers. Native standard fader mode delegates volume changes and touch
to the host volume handlers rather than directly changing audio samples.

This supports a design with a host state model plus bounded output scheduler.
It does not justify doing arbitrary message construction or blocking I/O on
the realtime audio callback.

## 7. Native features versus host application modes

The mode classes below were located through RTTI/vtables and their relevant
host calls inspected. They reuse the same native inputs and output serializers.
They are not evidence for hidden "enter plugin mode" device SysEx.

| Personality/mode | Recovered role / observed host-action paths |
| --- | --- |
| FaderSectionStdMode | Volume fader/touch, Solo, Mute, feedback and meter updates |
| EditSectionCommon / ChannelSelect | Track/target selection, Solo and automation-mode handling |
| PanConsole | Pan rotary, selection, input/output assignment and default-value handling |
| SendConsole / PanSendEdit | Send volume/pan, Mute, pre/post, assignment and touch state |
| InsertConsole / InsertSelect | Insert assignment, activation/inactivation, bypass and target changes |
| EQ / Dynamics / Insert ChannelSelect | Category-specific or general plugin selection and bypass |
| PluginEdit | Plugin page/control targeting, rotary/fader/switch/touch, defaults and learn mappings |
| RecordArm | Track record-arm actions and feedback |
| MemLoc | Memory-location host commands |
| NoSession | An explicit personality state when no session is available |
| BankZoom | Bank/nudge/zoom/navigation host actions and state |
| Transport | Jog handling, transport input, loop play/record and QuickPunch feedback |
| WinMgmt | Host window actions and floating/non-floating window indicators |
| Utility | Undo/Save state, keyboard/utility actions and meter-related controls |
| FaderGlobal | Console View, positions, modifiers, automation controls and Suspend feedback |
| ChannelView / PluginSection | EQ/dynamics/insert/send targets, page/bypass and plugin target state |

Representative anchors: `003.dll:65017C70` (meter updates),
`6503CD60` (loop/QuickPunch feedback), `65045700` (global automation feedback),
`65049CE0` (channel-view synchronization), `6504AA10` (plugin target state),
and `65010520` (host mode transition across all eight strips).

For Logic, implement a deliberate action/state adapter rather than forwarding
Pro Tools-specific tokens. Track IDs, plugin category conventions, modifier
chords, application window types and automation enums are host policies.
The physical controls themselves can be reused without reproducing Pro Tools.

## 8. Limits, safety and remaining protocol work

### Not established in this pass

- Reliable control/addressing of the distinct encoder-center indicators.
- Physical colors for button drives and both meter planes.
- Each individual LED-only address and two-color behavior on hardware.
- Native firmware diagnostics, firmware uploads, manufacturing/self-test or
  nonvolatile storage commands.
- A remote command model for analog gains, monitor/headphone knobs or local
  input/monitor routing. Local notification and LED control are insufficient.
- Complete native/MIDI Map ownership transitions or external reset semantics.
- A requirement for periodic hardware keepalive.
- The cause of the audio cuts or the related interrupted-display observation.

The nearby `DigiNet.sys` was checked against its INF: it is **Ethernet
support**, not evidence for a Digi 003 FireWire driver. Likewise, nearby
files named `ProToolsNative_FW_*` must not be assumed to be 003 firmware
based on their names. A complete lower-level reverse engineering effort
needs the actual device-specific driver/firmware and aligned bus traces.

### Audio-cut/display interaction

During the prior coordinated hardware trial, a cut coincided with loss of
part of `CH02TOP`; rewriting the whole cell restored it. Build 46 logs show
zero-DBC receive faults and stream restarts, with matching wire/DMA lengths.
There was no byte-aligned transmit capture proving the corruption's cause.
This DLL/framework research does not fix or explain that audio failure.

A future feedback scheduler should distinguish accepted, drained and
invalidated output, and repaint after confirmed recovery. It must not hide
an audio failure behind a successful repaint or automatically retry unknown
commands forever.

### Recommended reimplementation sequence

1. **Native input decoder:** strict bounded parsing, explicit component/event
   types and tests for column-zero release, fader packing, jog and shuttle.
2. **Typed feedback state:** ordinary versus two-drive LED profiles, raw meter
   planes, ring patterns and fixed display cells. Preserve current preview
   defaults and require qualification before enabling unknown fields.
3. **Safe motor state:** ten-bit position, touch arbitration, echo suppression,
   rate limiting and reconnect invalidation; qualify without DAW automation.
4. **Output scheduler:** change detection, coalescing, bounded queues,
   discontinuity handling and controlled full repaint.
5. **Logic adapter:** explicit action bindings and state feedback for transport,
   selection, Solo/Mute, pan, meters, track names and automation.
6. **Remaining qualification:** colors, center indicators, local modes and
   lower-level register/firmware gaps. Keep audio reliability work separate.

The existing [feedback encoders](../../Wire/Digi003/Digi003SurfaceFeedback.hpp)
cover the already integrated non-motor output formats; this research pass
does not silently enable additional hardware writes.

## 9. Evidence reproducibility

The local research retains:

- MCP program identity, imports/exports and full function inventories.
- Native resource bytes, RTTI/vtable links and component constructors.
- Serializer/parser decompilation with instruction cross-checks for critical
  packing/scaling and flag paths.
- Separate headless projects for both exact binary hashes.
- Framework state, cache, flash, batching, meter and value-conversion evidence.

The saved evidence is local to this session and is not copied into production
source. Function-entry export thunks and concrete native implementation
addresses are distinguished above. Recheck module hashes before applying
these addresses to a different driver release.

### Offline verification of this reference

The final checks used the two exact original binary files, independently of
the decompiler text:

- Recomputed both SHA-256 identities and confirmed the overlapping image bases.
- Parsed the PE resource table and matched all eight descriptors and all
  79 six-byte templates to the inventory above.
- Matched all four ring tables, meter scale/plane constants and fader scale
  doubles directly to their file-backed virtual addresses.
- Checked packing, input scaling and inverse motor scaling for all 8,192
  channel/ten-bit-position combinations.
- Checked all 2,048 row/column/press combinations, including column-zero
  release, and 524,288 channel/lit-mask/property-mask combinations for meters.
- Reran all six existing surface-feedback tests and the offline sender CLI
  regression suite successfully.
- Confirmed that the original GUI program remains the same `003.dll`.

These checks establish table/formula consistency and existing encoder
regressions, not additional physical color, motor or firmware qualification.

## 10. Subsequent implementation and external leads

The [build 47 candidate](README.md#build-47-native-surface-candidate-prepared-not-activated)
adds validated one-shot native driver commands, motor permission gating,
class-specific LED properties, pattern/meter rendering, ASCII cells and
read-only native input decoding. It does not enable an automatic DAW adapter.

Further tracing found the companion `003.dll.rsr` contains three checksum-valid
Intel HEX CODE images and established external resource/DSI/diagnostic leads.
The [external dependency report](EXTERNAL_DEPENDENCIES.md) records exact
provenance, extracted files, priorities and remaining target-identification
limits. This supersedes treating all nearby resource files as mere labels,
but does not establish an upload protocol or permit flashing.

The subsequent [DSI investigation](DSI_RESEARCH.md) traced hardware/DAL
delegation into `DigiPlatformSupport.dll`, distinguished compatibility stubs
from concrete card engines, and identified guarded non-003 firmware paths.
It does not change the native surface packet definitions or establish a
003-specific audio/firmware transport. Platform support and the real device
binding are the next lower-level targets.

The [platform/DAE follow-up](PLATFORM_DAE_RESEARCH.md) now authenticates the
003 Hedges backend and traces its DAL session/port lifecycle. It also finds
a separate `F0 13 00 40 ...` system-display sender through logical port 7.
This does **not** supersede the qualified `F0 13 02 40 ...` native LCD format:
the domains and ownership rules must remain separate until hardware-qualified.

The [kernel/settings follow-up](KERNEL_SETTINGS_RESEARCH.md) independently
traces macOS control traffic through isoch metadata stream 7 (second input,
third output endpoint). The host asynchronous callback is an error-notification
path, not a console-MIDI decoder. Stream identifiers, endpoint indices and
FireWire channel numbers are separate domains; existing native packet grammar
is unchanged by this research.

The [user-space bridge follow-up](USERSPACE_BRIDGE_RESEARCH.md) traces
CoreMIDI endpoint publication and mapped queues into that kernel path.
Three-byte user queue records must not be confused with the one/two-byte
wire metadata slots or the proprietary native command grammar.
