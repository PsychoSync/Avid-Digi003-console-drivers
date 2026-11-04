# Digi 003: kernel transport and hardware-settings follow-up

Investigated 2026-10-24 using owner-provided binaries. This is interoperability
research, not a recovered original source tree or a claim that every function
is understood. Addresses are module-specific; releases and platforms are not
interchangeable. Independent headless projects preserve the user's GUI analysis.
No hardware commands, installation, activation or firmware writes were performed.

This follows the [platform/DAE report](PLATFORM_DAE_RESEARCH.md).

**Later evidence:** [the user-space bridge follow-up](USERSPACE_BRIDGE_RESEARCH.md)
analyzes the newly supplied MIDI/helper/interface and Windows components.
This report preserves the identities and scope of the earlier inputs:
the old DAL and unresolved user-space filenames below are historical findings,
not statements that the newer files have not subsequently been supplied.

## 1. Windows DAL: filename resolved, but supplied version is too old

### Identity and binding

The supplied `Dalwdm.sys` is PE32 x86, image base `10000000`, 73,216 bytes.
Its version resource says **6.4.0.138**, with an embedded March 2004 build date.
SHA-256:

```text
bd225015460af0dfb6b791618ed35a4e06841cbffe5b3c8516cfda6c23e95d44
```

The tagged Pro Tools LE 6.4 `dalwdm.inf` matches the supplied Desktop INF
byte-for-byte. It explicitly binds:

```text
AddService=dalwdmservice,2,Dal_Service
ServiceBinary = %10%\system32\drivers\dalwdm.sys
```

This resolves the historical service-to-file link. The INF lists Digi 002,
002 Rack, FireHose and older PCI/USB devices, **not 003**. It does not establish
the package layout or supported hardware of every later Windows driver.

At `Dalwdm.sys:10002680`, the driver constructs `\Device\DAL0` and
`\DosDevices\DAL0`, corroborating the platform-support opener `\\.\DAL0`.
Its 99 PE imports are from `HAL.dll` and `ntoskrnl.exe`; no new proprietary
DLL dependency was established from this module's imports.

### Dispatch and ABI differences

`Dalwdm.sys:10002320` routes IRPs through a per-device major-function table.
The device-control slot leads through `10001240` to `100025D0`.
Registration routine `10002530` stores a handler and minimum input/output
sizes in a table indexed by `((ioctl >> 2) & 0xFFF) - 0x800`.
The upper-bound comparison is `0x59`; 65 static registrations were recovered.
These are implementation facts, not a reusable public ABI or a security review.

Selected entries:

| IOCTL | Handler in this SYS | Minimum input / output bytes | Meaning supported by tracing |
| --- | --- | --- | --- |
| `8000200C` | `10002420` | `0 / 4` | Device count |
| `80002008` | `10002470` | `0 / E0` | Device descriptors; handler advances by `E0` |
| `800020A8` | `1000E000` | `0 / AC` | Create legacy backend session |
| `800020AC` | `1000CDE0` | `4 / 0` | Release session |
| `800020B4` | `1000CEA0` | `4 / 0` | Start path |
| `800020B8` | `1000B660` | `4 / 0` | Stop path |
| `800020BC` | `1000D650` | `10 / 0` | Acquire logical port |
| `800020C0` | `1000D130` | `10 / 0` | Submit bytes |
| `800020C8` | `1000D210` | `10 / 0` | Release logical port |
| `800020CC` | `1000BEB0` | `10 / 0` | Cancel/purge-related path |

Sizes in this table are hexadecimal **minimums**, not complete structure
definitions. The later platform support uses `140`-byte raw descriptors;
the later DAE uses a `150`-byte create request/reply and `18`-byte byte-submission
request. Copying these between releases would be incorrect.

Most decisively, the later DAE's **003-identification IOCTL `8000219C`** has
no registration here and its normalized index `67` exceeds this dispatch
range. `100046A0` instead recognizes Digi 002 hardware IDs and returns type
`14` on its matching branch. `1000E000` selects a type-`14` backend.
This is useful **002-era corroboration**, not the missing authenticated
003 Windows kernel implementation.

### Control queues and the FireWire boundary

- `1000D650` allocates per-port state and rebuilds a scheduling bank through
  `1000B690`.
- `1000D130` has a special logical-port-6 route. Other traffic is copied in
  chunks of at most 16 bytes and passed to `1000D010`, which contains
  event/spinlock/ring-buffer queue operations.
- `1000B690` considers eight candidate logical ports and builds 1,024 schedule
  entries with per-selection counts capped at two.
- `100049C0` builds an internal-device-control IRP with
  `IOCTL_1394_CLASS = 0022021D` and submits an IRB through `10002030`.
  This is the Windows FireWire class-stack interface, not a newly missing DLL.

Thus user-space acceptance, queued bytes and physical control-surface updates
are distinct stages. The 16-byte scratch-copy bound is **not** a proven 003
packet limit; logical port 6 is not identified as a physical connector.
The older scheduling algorithm is not automatically an ASFW implementation
recipe. Optimized x86 decompilation omits important stack arguments; instruction
evidence takes precedence over inferred prototypes.

### Remaining Windows input

The high-value missing input is a **003-capable Windows driver package**,
preferably matching the 2012 user-space libraries, with its INF and SYS.
The supplied 2004 package cannot answer the `8000219C` path.
Do not substitute the already present `DigiNet.sys`: its 2012 INF explicitly
describes an Ethernet protocol driver (`NetTrans`, `MS_PACKET`), not the 003.

### DAL verification

The original hash/version/imports, all **15,294 instruction records**, all
**65 static IOCTL registrations**, key dispatch constants and tagged INF
identity passed offline checks. The initial inventory contains 346 function
records including external functions; additional handler labels were defined
only in a disposable analysis copy, with changes discarded.

Session evidence: `protocol-research/dal-kernel-verification.json`,
`dal-instructions/`, `dal-handler-instructions/`, `dal-handlers/` and `dal-all/`.

## 2. Authenticated macOS 003 kernel and bundled components

The GUI program called `Avid00Family2` corresponds to the supplied executable
`Avid00Family.kext/Contents/MacOS/Avid00Family`. The analyzed x86_64 kext is
417,888 bytes, bundle version **11.2.1**, SHA-256:

```text
1b39bc9ce7838b7bd2a3e323f77526b1ca48411635f60d8cabc0ff17b3b26a6f
```

Its plist explicitly matches `Digidesign 003`, vendor `A07E`,
`IOFireWireDevice`, class `com_digidesign_003AudioDevice` and user client
`com_digidesign_003UserClient`. Concrete `FW003AudioEngine`, input/output DCL
and connection-manager classes authenticate this as 003 transport evidence.

### Cross-check against the Pro Tools 10 host's loaded driver

The Mountain Lion Pro Tools 10.3.9 host's system bundle contains
`/System/Library/Extensions/Avid00Family.kext/Contents/MacOS/Avid00FamilyU`,
version **11.1.1**, 406,472 bytes, SHA-256
`65e0d6d23d4ed6f4e26724efd4dbddfa186e1dec178d242215628f59173a90df`.
The separately installed `/Library/Extensions` copy is 11.2.1. The actual
11.1.1 executable's `__TEXT,__text` section is byte-for-byte identical to the
analyzed 11.2.1 executable: both are `0x1C517` bytes with SHA-256
`aa71fdd25dcc00c7807c11b935bb3f369e852b63c99fde9ed7573193616e0c77`.
The `__DATA,__const` sections also match exactly (`0xF588` bytes).

This verifies instruction-level transport equivalence for the researched
functions, including packet scheduling and MIDI stream mapping, on the host
where passive CoreMIDI captures were made. It is **not whole-binary
equivalence**: version/build strings, `__TEXT,__const`, and mutable/common
data differ. Keep hardware observations attributed to the actual 11.1.1 host;
the 11.2.1 static instruction analysis is an exact code match, not the
installed-file identity. The 11.1.1 executable is preserved in the session
files as `macbook-Avid00FamilyU-11.1.1.bin`.

**Address convention:** all macOS code/data addresses below are unslid
Mach-O virtual addresses within this executable, not loaded kernel addresses,
FireWire registers, or Windows RVAs. `HAL:` identifies the separate bundled
HAL x86_64 slice. FireWire addresses are written explicitly as `FFFF:E000xxxx`.

The supplied bundle also includes:

| Component | Scope | SHA-256 of original whole file |
| --- | --- | --- |
| `HAL Plug-in.bundle/Contents/MacOS/HAL Plug-in` | x86_64 slice analyzed; i386 inventoried | `8573436d53287d509cdf75593b39f2ba54b026710fb6cd38859cc79dfbc2f31b` |
| `ProToolsMDFInfo.bundle/Contents/MacOS/ProToolsMDFInfo` | x86_64 data exports inventoried; no discovered functions | `4187b05a113a35feb93e8baa9d12ef4856ae6243748446efb3e5767eb0b03df8` |
| `ProToolsInfo.bundle/Contents/MacOS/ProToolsInfo` | Older i386/PowerPC module inventoried, not decompiled | `d3466b07a2dcc9352a2f51c1f6b7c2ab6c3b8e8f828aba2430b8fef8e42bf575` |

The `DeviceInfo003.chars` resources decode from comma-separated hexadecimal
text into a plist, **not firmware**: device type `103`, vendor `A07E`, model
1, `ProToolsLE=true`, `UseLLM=true`. These values describe this metadata
domain; do not confuse type `103` with Windows DAE type `17`.

### Register map and transaction semantics

| FireWire address | Observed purpose | Primary code address |
| --- | --- | --- |
| `FFFF:E0000000` | Status read | `13138`, `13178` |
| `FFFF:E0000004` | Command write | `13178`, `13AB8` |
| `FFFF:E0000008` | Two-quad host control destination | `130B8`, `12F38` |
| `FFFF:E0000014` | Two-quad host message destination | `130F8`, `12F38` |
| `FFFF:E0000100` | Packed input/output isoch channels | `13BEE` |
| `FFFF:E0000110` | Sample-rate selector | `13254`, `13B6E` |
| `FFFF:E0000118` | Clock-source selector | `132C6`, `134FE` |
| `FFFF:E000011C` | Optical-input mode | `132EC` |
| `FFFF:E0000120` | S/PDIF compatibility | `1331A` |
| `FFFF:E0000130` | Clock-lock status | `13C82` |
| `FFFF:E0000134` | Device sample rate | `13BAE` |
| `FFFF:E0000138` | Stream count | `13C1C`, `13C5C` |

Typed accessors explicitly byte-swap quad values. The lowest-level copying
routine does not silently convert endianness. `13B04` adapts low addresses
to `FFFF` FireWire transactions and retries only `IOReturn E00002D7`, at
most 30 attempts with 5 ms sleeps after that result. System FireWire command
objects are created/submitted/released; the absent IOFireWireFamily bodies
prevent assigning every virtual slot an exact API signature.

`12F38 SetupNotification` creates/activates a `400`-byte host pseudo-address
space and programs its destination plus a second destination `40` bytes
above it. Apparent `DEAD0000:CAFEBABE` values are initialization sentinels,
not the final host address. `12EE0 NotificationWrite` accepts a destination
low address of `40`, length at least four, and interprets byte-swapped
`1000`, `7058` and conditionally `9000` as error indications. It does
**not** decode console MIDI or native SysEx. `NotificationRead` is a stub.

### Startup, stop and clock

`12D26 InitializeDevice` waits 1,000 ms, checks status with bounded retries,
issues command/status `(2,0)`, sets up notifications, writes initial rate,
clock, optical and compatibility values, then issues `(3,3)`. Its final
command result is not propagated.

`11CC6 StartAudio` resets the sample-transform state, issues `(2,0)`,
sets the rate and allocated input/output channels, then issues `(1,1)`.
It continues through shared DCL scheduling and starts non-output programs
before output programs. `13BEE SetIsochChannels` packs
`(inputChannel << 16) | outputChannel` as a big-endian quad.

`11DAC StopAudio` issues `(0,0)`, stops shared transport, then issues `(3,3)`.
Names such as "idle" or "ready" for those values remain interpretation,
not firmware enum definitions.

**Important limitation:** `13178 SetCommandWaitStatus` polls up to 50
5 ms sleeps but does not synthesize a distinct timeout error when the desired
status never arrives. Its transaction return value alone does not prove a
successful hardware state transition. ASFW should not inherit this ambiguity.

`13254 SetSampleRate` supports 44,100 / 48,000 / 88,200 / 96,000 Hz as
selectors 0 / 1 / 2 / 3; other rates return `E00002C2`.
Clock selectors from `137A6` are Internal=0, S/PDIF=1, ADAT=2, Word Clock=3;
Word Clock exposure is conditional on the device model. `134FE` sets rate
before the requested clock selector. `132EC SetOpticalInput(bool)` writes
the inverted boolean; `1331A SetSPDIFCompatibility(bool)` writes 3 or 0.

The named 003 connection-manager bus-reset/wake hooks and shared
`ReconnectAfterBusReset` entries are stubs. The system isoch-channel reset
hook forwards outside this module. This does **not** prove resets require
no re-registration: complete generation-change/sleep/wake behavior remains
unresolved without the system-family and runtime context.

### Packet cadence, framing and DBC

`14EA8 SetupCIP` constructs the first quad from node ID and DBS, where DBS
includes audio plus one metadata/control quad. The second quad's base is
`90000000`; `10332` inserts FDF and SYT and places DBC in the first quad's
low byte before big-endian storage.

| Rate | Full audio frames per transmit block | FDF |
| --- | --- | --- |
| 44.1 kHz | 8 | 1 |
| 48 kHz | 8 | 2 |
| 88.2 kHz | 16 | 3 |
| 96 kHz | 16 | 4 |

`1048A OutputDCLCallback` chooses full-data or header-only packets.
Full blocks use SYT 0; header-only packets use `FFFF`.
DBC starts at zero and advances by the interval **only for full data**.
Header-only packets preserve it. This is not six audio frames in every
48 kHz packet, nor necessarily strict alternating full/empty packets.
`102A4 Start` resets phase, fallback accumulator and DBC. `102D2
SetPacketParameters` installs a rate-specific fallback base/fraction pair;
`14EA8 SetupCIP` sets the number of packet slots prepared by a callback to
`floor(0x3E80000 / (rate * 4)) + 3`:

| Rate | Fallback base / fraction | Packet slots per callback |
| --- | --- | --- |
| 44.1 kHz | 5 / `0x626` | 374 |
| 48 kHz | 5 / `0xBEA` | 344 |
| 88.2 kHz | 10 / `0xBFE` | 188 |
| 96 kHz | 11 / `0xBEA` | 173 |

The synchronization gate compares available RX frame-count entries
(`write - read`) against the **whole callback batch** and also requires
`param_2 == false`. If fewer than that batch are available, the callback uses
the fallback accumulator and leaves the RX read cursor unchanged. Once
eligible, it consumes RX counts until the callback has prepared 2048 audio
frames or reaches its slot limit. If the eligible queue is more than three
batches behind, it skips to `write - batch - 4` before consuming, keeping the
schedule from following a stale backlog. The gate is not merely the 8/16-frame
packet interval.

The callback loop itself is bounded by both the slot count and a `0x800`
frame budget; the latter advances by the full packet interval only when a
data packet is emitted. `AdjustOutputDCL` then rewrites jump labels for any
unfilled slots. Therefore, a loop-only simulation that treats every
configured slot as an on-wire cycle does not establish a sustained sample
rate. Short vectors such as 48-kHz RX counts `[8,8,8,0]` or `[6,6,6,6]` ->
`DDD-` validate only the phase branch. Startup, fallback, queue backlog and
the DCL jump schedule must all be modeled before promoting vectors to golden
cadence tests.

#### Offline scheduler model (Tahoe continuation, 2026-10-31)

The test-only [scheduler model](../../../../Tests/support/Digi003AvidSchedulerModel.hpp)
and [regressions](../../../../Tests/devices/Digi003AvidSchedulerTests.cpp)
encode independently expressed behavior from `102A4`, `102D2`, `1048A`,
`103B0` and `1133E`. They are not linked into the driver and do not change
build 50, RX rejection policy or any other device family.

The model includes four startup fallback callbacks, whole-batch RX admission,
32-bit cursor/2048-entry ring wrap, strict greater-than-three-batch backlog
correction, persistent signed phase and fractional fallback accumulator, and
the slot/2048-audio-frame limits. RX counts are supplied as a bounded snapshot;
concurrent DMA/RX publication is deliberately not simulated. Invalid snapshots
are explicitly rejected rather than interpreting overwritten ring contents.

`1133E` builds two transfer-label alternatives per slot (data/header-only),
with timestamp/callback transfers at the last slot of each of four groups.
`103B0` links both terminal alternatives of the previous group to the first
selected transfer in the current group's **prepared suffix**. It then links
each selected alternative to the following selected transfer. Thus a callback
that prepares fewer than the configured slots bypasses an unused prefix and
still reaches the last slot/callback. Tests traverse those links, including
group 3 to 0 and mixed data/header-only choices, rather than assigning wire
cycles to unprepared slots.

Fourteen focused sanitizer-enabled tests cover those rules, data-only DBC
advance/wrap, zero RX counts, partial RX batches, fallback/RX transitions,
stalls, reset reproducibility and sustained mixed counts at all four rates.
Sustained tests check accumulator/phase/frame conservation over repeated
callbacks; they **do not assert that a synthetic loop establishes the actual
on-wire sample rate**. Timing of DCL execution, transfer availability,
timestamp placement and live callback delivery remain outside this model.

For a future DriverKit candidate, keep the scheduler and RX count publication
in audio, with bounded SPSC ownership and reset only after callbacks join.
Prepare a complete batch from one stable count snapshot, then adapt its
selected transfers into consecutive immutable OHCI packets: skipped DCL
slots are not extra no-data packets. Preserve ordered PCM/DOT state and
advance wire DBC/audio frames only on full-data decisions. Host and wire
timeline ownership must be specified before this adapter is enabled; legacy
DCL jumps must not be copied into the generic transport. Use a default-off
Digi-only selection once an adapter exists, retaining the current producer as
the comparison path.

This is the offline-model milestone, not a deployable cadence candidate.
Original host error consequences and real RX/TX startup/timestamp phase still
need investigation; no relaxed DBC policy or hardware experiment is justified
by these tests alone.

`10E9E SetPacketSize` allocates `8 + 4 * DBS * interval` bytes:
616 for 18 audio plus one metadata slot at low rate, or 712 for ten plus
one at high rate. These lengths include CIP but not external FireWire
headers/CRC. A no-data DCL sends only the eight-byte CIP.

`10BD8` handles receive buffers with one receive-header quad before the
two CIP quads: payload starts at receive pointer +12, DBC at +7, SYT at
+10. It detects discontinuities, signals an error and resynchronizes.
Received frame count comes from actual packet length, not an assumed fixed
transmit block size; expected DBC advances by those received frames.

### Audio scaling, maps and stateful transmit transform

`11F3C ClipPCMOutput` calls float conversion, channel remapping and then a
stateful sample-byte transform. Original-file scalar/SSE constants establish
**2^23** output scaling and **2^-23** input scaling. "Int32" in converter
names means storage width, not full-scale 2^31 audio.

`177B9` saturates to `[-8388608, 8388607]` and writes big-endian words
`[40, sample23..16, sample15..8, sample7..0]` before the transform.
Wire slot 0 is metadata. The default audio maps are:

```text
Input, 19 wire slots:
[-1,0,1,2,3,4,5,6,7,16,17,8,9,10,11,12,13,14,15]
Output, 18 host channels:
[1,2,3,4,5,6,7,8,11,12,13,14,15,16,17,18,9,10]
```

`11F3C` then uses an engine state byte at object offset `490`, initialized
to zero on start. For each audio word it indexes the 256-byte
`FW003AudioEngine::sEncryptionKeys` table at `1ECA0` with the previous
state, XORs that table byte with sample-word byte +2, writes the result
back, and makes it the next state. Metadata words are skipped. It is
stateful across words/frames, not a single constant XOR. The symbol's name
does not establish cryptographic purpose; the table is not reproduced here.

The input conversion sign-extends/remaps 24-bit samples and applies
2^-23. No symmetric stateful transform was found in the traced input path.
Transmit and receive processing must not be assumed identical.

These are concrete constraints for comparing ASFW with the legacy driver,
**not proof of the current distortion or cut root cause**. Earlier project
work already recovered parts of this transport; no claim is made that every
fact above is new or absent from ASFW. No scaling, framing or transform code
was changed in this research pass.

### MIDI/control transport and user-client boundary

`1336E SetupAudioEngine` configures two input and three output ports.
The output labels are "Port 1", "Port 2", "Port 3 (Control)";
the output stream-ID table is `[0,1,7]`.

`1086E ScheduleMidiPacket` writes the first payload quad of an eligible
full-data packet:

```text
One MIDI byte: [81, midi0, 00, (stream << 5) | 1]
Two MIDI bytes: [82, midi0, midi1, (stream << 5) | 2]
```

It skips unsuitable/occupied packets and bounds candidate searches.
`109AA ProcessCompoundMIDIInputForPacket` examines the metadata quad of
each frame, accepts stream 0 into input port 0 and stream 7 into input
port 1, and appends one/two bytes into 512-byte circular buffers.
Thus control input is the **second input endpoint** and output the
**third output endpoint**, both using **stream 7**. These are not isoch
channel numbers or automatic command-line port arguments.

`6D8C` exposes user-client selectors 500..507 through the original method
table at `22760`:

| Selector | Resolved entry |
| --- | --- |
| 500 | `68C2 EntryStartMIDI` |
| 501, 502 | `6930 EntryStopMIDI` |
| 503 | `698E EntrySendMIDI` |
| 504 | `69FC EntryDiceSetRequest` |
| 505 | `6A5E EntryDiceGetRequest` |
| 506, 507 | Virtual-member encodings; not assigned raw function addresses |

`6CEA clientMemoryForType` maps input buffers from type `400` and output
buffers from type `800`, bounded by configured port counts. StartMIDI shares
engine lifecycle/state coordination rather than opening an independent
asynchronous FireWire MIDI transport. These are ABI landmarks, not a complete
reconstructed CoreMIDI component or proven ownership-arbitration model.
No additional button/LED/SysEx grammar was found in this kernel trace.

The error-report entry is a **separate selector 7**, not selector 507.
`6D8C getTargetAndMethodForIndex` maps it to
`6ACC EntryProToolsErrorReport`; that calls `29A6 ReportErrorsToClient`,
which runs the gated error check, returns the stored value at device offset
`0x264`, and clears it. `2A7E SignalDeviceError` stores the error and signals
the engine callback. This establishes a pollable error-report ABI, not what a
host does after receiving the error.

The installed universal Avid 003 MIDI executable was statically inspected
(x86_64/i386, Avid Team ID `4UYUA773XD`, SHA-256
`64d45e4a8705f5098abf0c58e8f1a07810266cf52471c838af3665687c356e0f`).
Its examined x86_64 `IOConnectCallScalarMethod` sites use selectors 500
(StartMIDI) and 501 (StopMIDI); no selector-7 call was found. It also has a
generic async Mach-notification wrapper that forwards messages to a supplied
target/action, but no error-specific target or response was established.
Therefore this MIDI component does not resolve the host reaction to
`SignalDeviceError`; do not infer that a DBC mismatch stops the audio engine.

### Bundled HAL and the missing low-latency server

The HAL plug-in is **present and analyzed**, not a missing file.
`HAL:287F` / `HAL:298A` handle direct-monitor properties `DGdm`, `DGml`,
`DGme`; the associated getters at `10FC`, `1107`, `1112` return unsupported.
The setters serialize device/parameter data through a remote CFMessagePort.
`HAL:E30` constructs its name from `com.avid.device.%s` and family UUID
`{F4CDDB0D-C92E-4914-82D7-178F384992DF}`.
`HAL:10B7` sends `OpLM` to open; `HAL:111D` sends parameter ID -250 for
direct-monitor enable.

The server and CoreMIDI component are absent from the supplied kext, but
a bounded follow-up found concrete installed inputs:

```text
/Library/Audio/MIDI Drivers/Avid 003 Family.plugin/Contents/MacOS/Avid 003 Family
/Library/Application Support/Avid/{F4CDDB0D-C92E-4914-82D7-178F384992DF}/LaunchdDaemon
/Library/Application Support/Avid/{F4CDDB0D-C92E-4914-82D7-178F384992DF}/DeviceInterface.dylib
```

The MIDI plist identifies `com.avid.firewire.midi.00family`, version 1.1.0,
factory `Create003FireWireMIDIDriver`. The executable's user-client findings
are summarized above. The official
`com.avid.00family.helper` launch-agent plist names `LaunchdDaemon` under
the same family UUID as the HAL client; adjacent `DeviceInterface.dylib`
is another strong server-implementation candidate. Metadata alone does not
prove which binary registers the message port. The plist spells the UUID
directory in lower case; the actual directory/receipt use upper case.
Nothing was changed or launched.

Official installer receipts corroborate these paths. Receipt package version
11.1.5 is not interchangeable with kext version 11.2.1 or MIDI version 1.1.0.
The LaunchdDaemon and DeviceInterface direct-monitor bridge was examined in a
separate focused static pass; it does not establish who consumes selector 7.
No live helper operation or hardware command was attempted.

System IOFireWireFamily/IOAudioFamily implementations would help resolve
virtual slots and reset behavior, but are lower priority than those
proprietary user-space components. Older bundled ProToolsInfo/InterLok code
remains inventoried only, not a newly missing transport file.

### macOS verification and coverage

Independent headless analysis exported/decompiled 1,202 kernel functions
and 812 HAL functions. The MDF slice contained data exports but no discovered
functions. Original Mach-O verification covered 62,195 literal instruction
occurrences plus 936 kernel instruction occurrences differing only at
validated relocation bytes, with **zero unexplained mismatches**. Counts
are export occurrences, not guaranteed unique instruction coverage.

The HAL x86_64 slice was checked against its exact universal-file byte range.
All 14 original bundle files were rehashed unchanged. Register immediates,
byte swaps, sample constants/maps, method tables, MIDI packing and transform
state accesses were checked against original-file evidence.

Session evidence includes `mac003-inputs/byte-verification.json`,
`numeric-facts.json`, `inventory.tsv`, `mac003-kernel/`, `mac003-hal/`,
`mac003-mdf/`, `mac003-verify.py` and `mac003-research-report.txt`.

## 3. DHS: real settings paths, but 003 applicability remains gated

`DHS.dll` is Windows PE32 x86, base `10000000`, SHA-256:

```text
b4d2744946e88c7196cb53f4dce420c209d86cefd57ead42c38a4ffb08a2bb6c
```

The whole-module inventory contains 1,060 PE imports, 31 named exports,
7,015 Ghidra function records, 2,905 defined strings, 85 named vtables and
3,839 scanned slots. Detailed tracing was selective, not full comprehension
of every function.

### API, dependencies and device identifiers

The five meaningful public APIs are `_DHS_Init@0`, `_DHS_Free@0`,
`_DHS_DoHardwareSetup@16`, `_DHS_AddCallback@4`, `_DHS_RemoveCallback@4`.
The remaining named exports concern C++ exception/type support.
`10003670 DoHardwareSetup` initializes/reuses the DFW application and
dispatches into the peripheral/UI manager; initialization itself is not a
hardware setter.

DSI contributes 20 imports, including sample-rate, peripheral values/options,
enumeration, routing mute and TDM mute operations. There is no dedicated
input-level setter import or native 003 MIDI/surface sender.
`AFnd.dll` is a direct dependency with ten imports and was not present in the
supplied directory. `DigiTrace.dll` is genuinely runtime-loaded through
`10066F60`, with procedure resolution at `10067350`; its activation,
formatting and trace-path functions are diagnostic, not a missing wire codec.

Resources contain "003" and "Digi 002", and a `DHS_Hedges` class exists,
but no verified crosswalk was found from that class or DSI peripheral types
to DAE's authenticated `17 = 003`. **Equal numeric enum values across those
interfaces are not sufficient evidence.**

### Traced behavior

| Path | Concrete observation | Qualification |
| --- | --- | --- |
| `100169E0` | Calls DSI sample-rate setter, reports localized errors; conditionally adjusts property 2 at rates below 48,001 | Real generic setter; no authenticated 003 target gate |
| `1001D9F0` | Brackets route/source selection with `DsiRouter_Mute`, filters options/rates, writes properties `29` and 2 | Generic peripheral path, not proven 003 monitor mute |
| `1003C480`, `1003C5E0`, `1003C8A0` | Hedges UI reads/writes properties 2, 3, 5, `3B`; change callback through `100117A0` with operation `2720` | Hedges product mapping and final hardware semantics unresolved |
| `100194E0` | Temporarily calls `SetAllTDMPeripheralsMute(1)` while constructing/displaying setup UI, then restores 0 | TDM safety bracket, not 003 speaker-mute capability |

Property IDs/operation values above are hexadecimal. UI labels "Optical
Format", "Input Gain" and "Monitor" also occur in older Digi 001/AudioMedia
and other device-family resources. They do **not** prove 003 analog gain,
monitor, optical or mute setters. The macOS optical/clock register encodings
in section 2 have stronger authenticated 003 evidence than those DHS labels.

The useful boundary is DAE setup dispatch -> DHS UI/settings objects ->
DSI peripheral APIs. A full DAE callback-installation trace, a DSI-to-DAE
device-type crosswalk and a version-matched Windows kernel remain gaps.
No new hardware control is justified by DHS alone.

### DHS verification

The original PE identity/import/export inventory, 2,211 instruction records
across 13 critical functions and all 15 entries of the `DHS_Hedges` table
at `10080B1C` were checked against original bytes. All matched.

Session evidence: `protocol-research/dhs-pe-inventory.json`,
`dhs-inventory/`, `dhs-dsi-callers/`, `dhs-settings-paths/`,
`dhs-dynamic-device-xrefs/`, `dhs-class-factory/`,
`dhs-verification.json` and `dhs-research-report.txt`.

## 4. Next-file priorities and unchanged implementation

1. The actual **host-side consumer of selector 7** (for example the
   version-matched Avid audio application/framework): determine whether and
   how a reported device error affects streaming. The MIDI plugin does not
   answer this.
2. A **003-capable Windows driver package with INF/SYS**, ideally matching
   the 2012 user libraries; the supplied 2004 DAL is not that implementation.
3. **AFnd.dll**, newly confirmed direct DHS dependency. Useful for unresolved
   settings infrastructure, lower priority than actual transport components.
   **DigiTrace.dll** remains an optional diagnostic lead.
4. System IOFireWireFamily/IOAudioFamily implementations for unresolved
   virtual slots and reset behavior.

The bundled HAL and device-info resources are already present; they need not
be supplied again. Older ProToolsInfo/InterLok and previously extracted
firmware candidates remain separate, lower-confidence follow-up work.

Only research documentation changed in the project. Installed build 46 and
prepared build 47 retain their recorded driver hashes. No runtime experiment
established an audio-cut/distortion cause, display ownership rule or firmware
effect. The new packet/audio findings should guide a deliberate comparison
against ASFW, not speculative gain changes or unqualified hardware traffic.
