# Digi 003: Mac Pro Tools host-framework investigation

Investigated 2026-10-25. This is an independently written interface description,
not a reproduction of proprietary source. Only static inspection was performed:
no Pro Tools execution, firmware operation, hardware transmission, installation
or activation.

## 1. Identity and bounded coverage

Target: the i386 Mach-O library
`Pro Tools.app/Contents/Frameworks/Pro Tools.framework/Versions/A/Pro Tools`,
46,679,488 bytes, from the supplied Pro Tools 10.3.9 installer.
SHA-256:
`f7dba3cd092cb226d78b8139b5bc235b28996b0f6362d05ef5a96da27c594dcb`.
All addresses in this report are virtual addresses in that library.

The existing GUI project `/Pro Tools2` was read through its loopback HTTP
bridge, without changing its analysis, names or types. The redundant headless
import was stopped once the already analyzed exact-hash GUI program was
accessible. The GUI inventory contains 68,849 functions including 5,533
externals. This investigation follows the concrete Hedges/003 host, HWC,
DAE and CoreMIDI boundaries; it is **not an exhaustive review of every
function in the 45 MB library**.

Offline verification checks all exported instruction bytes for 34 selected
functions against the original Mach-O: 3,020 unique instruction addresses
match. Two type-descriptor name pointers also match the original binary.
The evidence, read-only query utility and verifier are retained in the session
research files. A large generic firmware/error handler was inspected as a lead,
but is excluded from those selected-function verification counts and from
003-specific implementation claims.

This extends the [Mac personality report](MAC_PERSONALITY_RESEARCH.md) and
the [DAE/platform investigation](PLATFORM_DAE_RESEARCH.md).

## 2. Two real host adapters, not one universal port number

The library contains both `THWCHedgesPersonality` and
`THWCHedgesMidiPersonality`, with their name pointers at `028599B0` and
`029189C0`. Their useful boundaries are:

| Boundary | DAE/logical-port personality | CoreMIDI personality |
| --- | --- | --- |
| Initialization | `00CD5710` | `01C639B0` |
| Serializer output callback supplied to HWC | `00CD5890` | `01C63F00` |
| Outgoing adapter | `0025FC60` -> imported `FicSendMidi` | `01C63AA0` -> endpoint output interface |
| Input | `00260050` | receiver thunk `01C64630` -> `01C63CB0` |
| Destruction | `00CD58D0` | `01C63D80` |

The initializer in each column supplies its own output callback and a host
context to the HWC factory interface at virtual offset `+08`, then marks the
personality initialized. This closes the host side of the previously traced
Mac HWC serializer callback. It does not reveal an additional ownership SysEx
inside either initializer.

### DAE route

`00CD5890` forwards the serialized message descriptor to `0025FC60` with
logical port **7**. The wrapper passes peripheral handle, port, byte pointer
and length to imported `FicSendMidi`. `nm -m` binds that symbol, along with
`FicOpenMidiPort`, `FicCloseMidiPort` and `FicGetDsiPeripheralPtr`, to **DAE**.
They are not direct imports from the FireWire kext.

`0025FB80` opens logical ports 7 and 6 with callback `00260050`, with state and
peripheral-code gates. The observed numeric device gates include `5B`, `6C`
and `93`; they should not be substituted for Windows DAE enum values merely
because they are all device identifiers. The send wrapper also has a lock
boundary and conditional state checks; it is not a raw unconditional write.

**Logical port 7 is not evidence for CoreMIDI endpoint index 7, a user-facing
port label, or a new FireWire slot mapping.** Retain the already researched
Mac kext/CoreMIDI bridge for those lower-layer mappings.

### CoreMIDI route

`01C63FF0` constructs the Hedges MIDI personality and enumerates output and
input objects. It recognizes these exact 003 endpoint names:

- `FW 003 MIDI MidiControl`
- `Avid 003, Port 3 (Control)`
- `Digidesign 003, Port 3 (Control)`

The same search includes 002 aliases. Therefore, these are compatibility names,
not three additional physical ports or three independent protocols.
The matching output object is retained at host offset `+84`; the corresponding
input side installs a `HedgesRawMidiReceiver`.

`01C63F00` guards output with `THWCMidiPersonality_MIDIOutLock` and calls
`01C63AA0`. The latter's decompiler omits ABI details around a tail jump.
Its instructions explicitly load the descriptor's byte pointer and length,
take the output interface at endpoint `+18`, add the host's `+90` context,
and jump through virtual offset `+10`. Do not infer a missing wire command
from that tail jump.

The general CoreMIDI output engine at `01F42690` supports buffered output or a
local packet builder. `01F3C2E0` reaches imported `MIDISend` only when the
destination and output-port handles exist. Timing accounting and a conditional
wait also surround that path. These host scheduling details are not a recovered
003 wire pacing constant and were not copied into DriverKit.

## 3. Separate direct/ad-hoc MIDI handling

`01D32230` builds another control-name list containing the three 003 aliases
above. `01D31BE0` selects matching objects and separately searches for
`FW 003 MIDI AsyncMidiControl` and the corresponding 002 name. This establishes
a separate asynchronous endpoint role; it does not justify routing ordinary
LCD, motor or LED output to that endpoint.

Its receiver thunk `01D32E20` reaches `01D319A0`, which handles complete and
fragmented SysEx using a legacy accumulation buffer and dispatches
through `0026E390`. The host also has special handling for the three-byte
`90 00 10` control event. Following it reaches application transport actions
and modifier/settings logic at `01D317E0`. The Hedges personality receiver
`01C63CB0` has a similar special case before forwarding into the HWC interface.

**That event is not a heartbeat, ownership response or startup handshake.**
The apparent special handling is application behavior. No automatic response
or speculative keepalive was added to ASFW.

The legacy DAE callback `00260050` separately classifies short messages and
SysEx start/continuation/end records, supplies logical port 7 in its descriptor,
and dispatches host handling before the HWC fallback. The new driver's existing
running-status/fragmentation parser should remain defensive; there is no reason
to reproduce legacy unchecked-buffer assumptions.

## 4. What this does and does not establish

Established:

- The real Mac host receives the serializer callback identified in the Mac
  003/HWC bundles, rather than the launcher implementing the transport.
- Native Hedges output has a concrete DAE logical-port-7 path and a distinct
  CoreMIDI endpoint path. Port names, DAE logical ports and FireWire slots are
  different namespaces.
- Named control and asynchronous endpoints are intentionally separated.
- Some special-looking MIDI events trigger DAW actions, not device setup.
- CoreMIDI delivery checks live handles and has its own buffering/timing.

Still open:

- No authenticated universal ownership-switch/startup sequence was recovered.
- No new cause or fix for zero-DBC receive rejections or audio cutouts emerged.
- The host's timing logic is not a reason to change ASFW PCM, gains, receive
  validation, restart policy or transmit pacing.
- `DsiCheckForFPGAUpdates` and `DsiPerformFPGAUpdates` are imported from DSI.
  Both occur in generic error/update handling at `0154F310`; this pass does not
  establish that they implement the 003 update path. Do not invoke them.
- Host actions, UI identifiers and internal virtual calls are not new native
  hardware commands.

## 5. Experimental build 48

Build 48 carries forward build 47's native command API, input decoder, LED
properties, rings, meters, LCD and explicitly permitted motor probes. It adds
one narrowly scoped command justified by the earlier authenticated
`DAE.dll:620B1090` system-display sender:

```text
F0 13 00 40 address writeMask 00 d0 d1 d2 d3 d4 d5 d6 F7
```

This is deliberately separate from the existing native-personality family
`F0 13 02 40 ...`. Valid addresses are `00..07` and `10..17` hexadecimal.
Regular cells have seven printable ASCII characters and mask `7F`.
The final cell of each row, addresses 7 and 23 decimal, has six meaningful
characters and mask `7E`; ASFW deterministically pads the unused byte with a
space instead of reproducing the original sender's stale byte.

The new `SystemDisplay` command is appended as kind 9 to selector 1020's
existing version-1, 40-byte request ABI. The reply remains eight bytes and
means queue acceptance only. Old kinds retain their numeric values; old
drivers reject the new kind rather than gaining support through previews.
Unused fields, flags, address, character count and printable range are checked.
No automatic display writes, ownership changes, retries or motor moves occur.

The CLI's `--system-lcd-text` selects this validated driver command and retains
dry-run-by-default behavior. Actual transmission requires build 48 and explicit
`--transmit-feedback`; only the existing control route is allowed.

See the [build 48 preparation and hardware test order](README.md#build-48-host-informed-candidate-prepared-not-activated).

## 6. Best additional files

The target's Mach-O load commands explicitly name private frameworks
`DAE.framework`, `DSI.framework` and `DigiPlatformSupport.framework`. Their
matching i386 executables are the most useful next Mac bridge evidence:

1. `DAE.framework/Versions/A/DAE`: resolves the newly verified Fic host boundary.
2. `DSI.framework/Versions/A/DSI`: resolves DAE/platform and peripheral behavior;
   Windows DSI is useful context, not its ABI-compatible replacement.
3. `DigiPlatformSupport.framework/Versions/A/DigiPlatformSupport`: follows
   the Mac platform/service boundary if reached from those first two.

These were absent from the extracted app's private `Contents/Frameworks` paths
when checked. That is not proof they are absent from every installer component
or application-support package. Prefer matching **32-bit/i386 10.3.9** files,
not a random newer 64-bit release. Complete framework bundles preserve symlinks,
resources and version metadata.

CFnd, DFW and AFnd are additional declared dependencies, but are lower priority
than those concrete transport boundaries. Nothing here establishes another
mandatory surface-codec binary. Existing Mac kext, HAL, MIDI plugin and helper
evidence remains essential; this application framework does not replace it.
