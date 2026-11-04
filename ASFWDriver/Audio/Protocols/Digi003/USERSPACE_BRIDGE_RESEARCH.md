# Digi 003: user-space bridges and newer Windows DAL

Investigated 2026-10-25. Read-only interoperability research of owner-provided
binaries, using independent Ghidra projects without changing the GUI project.
This follows the [kernel/settings study](KERNEL_SETTINGS_RESEARCH.md).
No original binary, installed driver or hardware state was changed.

The subsequent [Console/ASIO and x86 AFnd study](CONSOLE_ASIO_RESEARCH.md)
analyzes the newly supplied Windows components. It closes the AFnd architecture
gap described here; this report retains the prior x64 file's identity and results.

Addresses must be qualified by module. Mach-O addresses below are unslid
virtual addresses in the specified **slice**, not loaded addresses or register
offsets. PE addresses belong to the stated module/version, not another DLL
with the same image base. Whole inventories are not claims of complete
understanding; detailed tracing is selective.

## 1. macOS CoreMIDI component: the user/kernel bridge

### Identity and applicability

The supplied `Avid 003 Family` is universal x86_64/i386. This pass analyzes
the x86_64 slice; the GUI's `x86-64-cpu0x3` suffix is an architecture label.

| Identity | Value |
| --- | --- |
| Whole-file SHA-256 | `64d45e4a8705f5098abf0c58e8f1a07810266cf52471c838af3665687c356e0f` |
| x86_64 SHA-256 | `2fc344b44fb6db32a493e5f6e0782964c577ef5d61008101a9cbba9b347e7e63` |
| Slice location | Original offset 4,096; length 72,224 bytes |
| Inventory | 117 exported function bodies, all decompiled; 765 defined strings |

`MIDI:38A8 FW003Factory::initWithDriver` explicitly matches
`com_digidesign_003AudioDevice` and registers service-arrival/termination
notifications. This authenticates the path to the previously analyzed kext.
It does not imply that every generic `MAFireWireMIDIDICE` symbol here refers
to a different hardware family.

`MIDI:3152 driverInstanceMatched` builds CoreMIDI entities from driver registry
properties including `MAMIDIPortsInfo`, `MAMIDIInputCountsKey`,
`MAMIDIOutputCountsKey` and `MAMIDIPortNamesKey`. `MIDI:3622` finds/reuses
devices through FireWire `GUID` stored as `com.m-audio.FW.GUID`.
Endpoint counts are driven by metadata rather than assumed symmetric
input/output connector counts.

### Start/stop and mapped queues

`MIDI:3F30 openConnection` calls `IOServiceOpen` with user-client type 0.
`MIDI:2153 initWithDevice:driver:service:` opens the connection and starts
the device instance. `MIDI:2587 start` rebuilds endpoint arrays and calls
scalar selector **500**, matching the kernel's `EntryStartMIDI`.
It retries only `E00002D8` with two-second sleeps and a bounded retry count.
It marks the instance running on success and creates a driver-run-loop
input timer whose original-file interval is **1/1500 second**.

`MIDI:2508 stop` clears running state, invalidates the timer and calls
selector **501**, matching `EntryStopMIDI`. `MIDI:1F92` stops on sleep;
`MIDI:1F58` starts on wake when the asleep flag was set. These user-space
actions complement the previously observed kernel subclass stubs; they
do not establish complete FireWire bus-reset recovery.

`MIDI:299D rebuildEndpointArray` enumerates CoreMIDI sources and destinations,
assigns endpoint reference contexts and initializes port objects.
`MIDI:4AB4 TUserMIDIPort::Init` maps:

- input endpoint `n`: memory type `400 + n`;
- output endpoint `n`: memory type `800 + n`.

These hexadecimal values match the kext's `clientMemoryForType` handling.
Output mappings contain timestamped and secondary packet queues; each
has 128 slots of 16 bytes, with producer/consumer bookkeeping.
The secondary queue begins `808` bytes above the timestamped queue base.
`MIDI:2EFC` / `2F60` write timestamp, byte count and byte payload, then
advance the producer index modulo 128.

**Important connection:** ordinary outgoing CoreMIDI data in `MIDI:2253`
is written into mapped queues. It is not sent through a selector-503 call
for each MIDI message. Selector 503 exists in the kernel, but its existence
does not identify this component's normal send route. The kernel drains
these queues into the previously recovered isoch metadata stream.

### Scheduling and input parsing

`MIDI:2253 send:viaPort:` converts CoreMIDI host timestamps to nanoseconds,
splits content into chunks of at most **three** bytes and writes queue
records. Timestamps older than the last scheduled timestamp for that
destination use the secondary queue; other records use the timestamped
queue and update that destination's timestamp. The method tracks SysEx
start/end state and bounds queue-full waiting with 10 ms sleeps.

These three-byte records are **not** the wire metadata format. The kernel
packetizer previously traced in [the kernel study](KERNEL_SETTINGS_RESEARCH.md)
places one or two MIDI bytes in a suitable metadata quad. Queue records,
MIDI messages, CIP packets and control-surface commands are separate layers.

`MIDI:2736 checkForMIDIInput` reads circular input bytes using `MIDI:4B34`,
feeds `MIDI:48DC TMIDIParser::ParseMIDIByte`, constructs CoreMIDI packet lists
and calls `MIDIReceived`. The parser handles MIDI running status, realtime
bytes and SysEx fragments; it does not contain the proprietary LED/button
command grammar. Packet timestamps are assigned using current host time
during parsing, not recovered per-byte hardware timestamps.

`MIDI:34C7` advertises maximum SysEx speed **3,125 bytes/s** and advance
scheduling time **15,000 microseconds**. The latter is an immediate numeric
constant in the instructions; a decompiler misleadingly renders it as a
function symbol at the same numeric address. These properties are scheduling
metadata, not proof of achieved wire throughput or delivery.

### Dependency and verification limits

The component links system CoreMIDI, IOKit, CoreFoundation, Foundation,
CoreAudio/CoreServices and system runtimes. It does not establish another
missing proprietary MIDI codec. Optional device-icon lookups are cosmetic.
The i386 slice was not decompiled in this pass.

The extracted slice was checked against its exact original universal-file
range. All **3,718 exported instruction records** matched the original slice.
Timer/scheduling constants were decoded from original bytes.
Session evidence: `midi003-evidence/`, `MIDI003-x86_64`,
`midi-afnd-verification.json`, `verify-midi-afnd.py`.

## 2. AFnd: format infrastructure, with an architecture mismatch

The supplied `AFnd.dll` is **PE32+ x86_64**, base `180000000`, SHA-256:

```text
208f8630b87bc3e5e514116b8553c561ffd1b03bfe23052d4d8644d902af62e4
```

Inventory: 133 PE imports, 178 named exports, 1,377 exported function
bodies/decompilations, 715 defined strings. Direct dependencies are
`CFnd.dll`, `MSVCP90.dll`, `MSVCR90.dll`, `KERNEL32.dll`, `USER32.dll`.
There is no DSI/DAL import in this supplied module.

The prior **32-bit** DHS requests ten AFnd symbols, all belonging to
`AFnd_StemFormat` / `AFnd_StemFormatIter`: format enumeration, comparisons,
format names and channel/pair widths. The supplied **64-bit** AFnd exports
corresponding class functionality, but **none of the ten exact x86-decorated
import names**. It cannot be the load-compatible dependency of that DHS.
Do not equate matching class names with a verified cross-architecture ABI.

Concrete examples in this supplied module:

- `AFnd:180001195 GetFormatWidth` resolves through a format-indexed
  width table at `180041000`.
- `AFnd:1800014DD GetFormatPairWidth` uses another table at `180041040`.
- `AFnd:1800017D0` initializes context-specific stem-format iteration.

Other exported families concern audio format conversion, fades, resampling,
dither and region/channel naming. Those utilities are not evidence that
the 003 kernel uses these conversions, nor justification for changing
ASFW's sample scaling or analog gains. The recovered DHS-to-AFnd link is
format/UI infrastructure, not a hidden hardware-control sender.

All **29,435 exported instruction records** matched original PE bytes.
The PE import/export tables and DHS import-name comparison are retained
in `afnd-pe-inventory.json` and `midi-afnd-verification.json`.
Detailed function evidence is in `afnd-evidence/`.

**Remaining dependency:** a matching **32-bit AFnd.dll** would close the
original DHS load dependency. It is lower priority for native 003 transport
than the concrete kernel/MIDI/helper paths. The x64 VC9 and CFnd dependencies
matter only for investigating this x64 AFnd in its own matching environment;
their absence from a headless project is not a missing proprietary protocol.

## 3. Newer Windows DAL: authenticated 003 host-to-kernel path

The GUI's `dalwdm2.sys` is the replacement Desktop `Dalwdm.sys`, not the
old 2004 input preserved in the earlier report.

| Identity | Value |
| --- | --- |
| Format | PE32+ AMD64, preferred image base `00010000` |
| File size/version | 182,104 bytes; 10.3.0.28, September 2012 |
| SHA-256 | `f5e6517c94cbc710df0f117a46dc4749106a29340e14e61374b72426d38ed998` |
| Inventory | 537 function records, 160 defined strings, 100 imports, one named data export |

All imports are from `ntoskrnl.exe`; no missing proprietary transport DLL
is identified by the import table. The named CPU-time data export is not
a surface API. Addresses in this section belong to this AMD64 SYS.

### Identification and installation are separate questions

`DAL:161A0` recognizes Digi 002 and 003 hardware IDs, including
`1394\DIGIDESIGN&_003` and `1394\DIGIDESIGN&003_RACK`, as shared backend
type `14`. `DAL:19F70` classifies a lowercased hardware ID into a global:
default 1, substring `digidesign&_003rack` -> 2, otherwise substring
`digidesign&_003` -> 3. These literal rack spellings differ; do not silently
normalize them or infer every rack's actual classification.

`DAL:2DA10` registers **IOCTL `8000219C`**, whose handler `1AB00` returns
that four-byte global. The prior DAE query chooses public Digi 002 type `14`
for result 1 and public 003 type `17` otherwise. This now joins DAE's verified
product metadata to an **actual 003-aware kernel branch**.
The query/global and session are not generalized multi-device APIs.

The supplied 2012 `Dalwdm.inf` identifies `dalwdmservice`, `%12%\dalwdm.sys`,
AMD64 and version 10.3.0.28, but lists **PCI devices only**, not 003/1394.
Thus the binary is 003-aware while its supplied INF does not explain
installation of that personality. A matching 003 INF/device stack remains
useful evidence.

The separately supplied 2014 `Avid00Console.inf` binds the same console
hardware ID to service `AVID003` / `Avid00Console.sys` with audio/MIDI
registration. No DAL-to-that-SYS delegation was established, so its binary
was not expanded into a second kernel investigation. Coexistence and common
hardware IDs are not a proven call chain.

### DAE-compatible ABI and corrected drain semantics

`DAL:28B20` creates `\Device\DAL0` and `\DosDevices\DAL0`.
`DAL:288C0` dispatches through a registry with 83 hexadecimal slots and
32-byte entries; 88 registrations include fixed and variable-length handlers.

| IOCTL | Handler | Minimum input/output, hexadecimal | Observed purpose |
| --- | --- | --- | --- |
| `80002008` | `247D0` | Variable | Raw device descriptors, stride `140` |
| `800020A8` | `1FC40` | `150 / 150` | Create/configure session |
| `800020AC` | `1DD70` | `8 / 0` | Release session |
| `800020B4` | `1DE90` | `8 / 0` | Start |
| `800020B8` | `1BEE0` | `8 / 0` | Stop |
| `800020BC` | `1EA00` | `18 / 0` | Acquire logical port |
| `800020C0` | `1E270` | `18 / 0` | Submit bytes |
| `800020C4` | `1DF30` | `18 / 18` | Receive bytes |
| `800020C8` | `1E3C0` | `18 / 0` | Release logical port |
| `800020CC` | `1C060` | `18 / 0` | Wait for transmit queue drain |
| `8000219C` | `1AB00` | `0 / 4` | Global device-variant query |

This matches the later DAE/platform `150` session, `18` port and `140`
descriptor sizes, unlike the 2004 layouts. The session reply carries an
eight-byte kernel pointer; DAE's two 32-bit words are consistent with that
representation, not necessarily two independent handles.

Port requests carry an eight-byte session at +0, port at +8, byte count
at +`C`, and eight-byte buffer address at +`10`. These recovered fields
do not constitute a complete safe/reusable public ABI.

**Correction to earlier shorthand:** `800020CC` is now traced as a
transmit-queue-drain wait, not shown cancelling or purging. It can return
after a bounded iteration limit, so it is not proof of physical delivery.
The receive handler limits an individual read to `10` bytes.

### Local queues, packet embedding and the async exception

The concrete lower path is:

```text
DAE -> platform DAL0 -> DAL IOCTL dispatcher
    -> local session/port queues and packet construction
    -> internal-device-control IRP / IOCTL_1394_CLASS
    -> Windows FireWire class stack
```

`DAL:1EA00` allocates logical-port state. `1A9D0` builds 1,024 schedule
slots from eight candidate ports, capping per-selection count at two.
Ordinary `1E270` submissions copy at most 16 bytes into scratch then
enqueue through `1E120`; this is not a maximum native command length.

`1CEB0` / `1CBE0` drain those queues into stream control quadlets with
payload bytes at +1/+2, count in byte 3's low two bits and port in its
upper three bits. `1D540` / `1D2A0` perform corresponding receive extraction.
`1E670` also feeds asynchronously delivered control quadlets to `1D2A0`:
the Windows receive path is **not established as exclusively isochronous**.

**Special logical port 6** bypasses the ordinary transmit queue.
`1BF80` creates one/two-byte control quadlets and submits async writes to
**`FFFF:E0000400`** through `1AD60`. This is concrete bus-address evidence,
not proof port 6 is the console, a particular physical connector, or the
proper route for ASFW's native feedback. Do not redirect stream 7 traffic
on that inference.

`1AD60` serializes writes and constructs standard FireWire IRBs.
`16E80` and `16FC0` submit internal IRPs with major `0F` and
`IOCTL_1394_CLASS = 0022021D`; synchronous and completion-driven variants
are present. The traced retained target is the PDO saved at backend +`18`;
the attached-stack object at +`20` is distinct. A pointer to a lower device
does not establish the complete installed Windows stack filenames.

The local isoch path allocates channels/resources (`1B100`), attaches and
listens/talks (`1D760`), processes completed streams (`1E7A0`), detaches
descriptors and reattaches in completion `1A250`. These are actual local
transport operations, not a proxy to an unidentified imported engine.
Register examples corroborate channel/rate writes at `FFFF:E0000100/0110`;
this release also writes `FFFF:E0000104` with 2. They are **not** a complete
or hardware-qualified standalone startup recipe.

### Verification and remaining Windows gaps

All **25,314 instruction records**, **182 labelled byte claims** and
**88 registrations** (including four variable-handler registrations)
were checked against the original PE with zero mismatches.
Evidence: `dal2-research-report.txt`, `dal2-instructions/`,
`dal2-byte-claims.json`, `dal2-verification.json`, `verify-dal2-pe.py`.
The old 2004 report/project remains historical evidence.

The remaining missing Windows evidence is now primarily the **matching
003 installation INF/catalog/service/filter stack**, not an unidentified
transport DLL. Installed HardwareIDs, Service/ImagePath and
UpperFilters/LowerFilters/stack information would disambiguate it.
Physical port naming, complete reset/error/clock/firmware state machines
and exact cross-release equivalence remain unresolved.

## 4. Helper/interface: HAL monitor requests reach actual 003 registers

Both supplied binaries are **thin i386**, not x86_64 slices. They match the
installed originals byte-for-byte:

| Module | Size | SHA-256 |
| --- | --- | --- |
| `LaunchdDaemon` | 9,009,808 | `c781154314c68168e3a2b49934d0415f66cf5d4fe89fe6e80bdfd2550ec53e43` |
| `DeviceInterface.dylib` | 588,624 | `19e88d23b4f0211e4809d4c70eb2597f0c0bd4aaa64db8807a4bce3b0762f50d` |

Here `Daemon:` and `Interface:` qualify unslid i386 virtual addresses.
Cross-architecture communication with the x86_64 HAL/kernel is IPC/IOKit,
not evidence that the dylib can load into an x86_64 process. These historical
helpers cannot simply be executed on modern macOS without 32-bit support.

### Actual server ownership and client lifetime

`Daemon:425F0` constructs
`com.avid.device.{F4CDDB0D-C92E-4914-82D7-178F384992DF}`.
`Daemon:42170` creates the **local** CFMessagePort with callback `404E0`,
forwarding into `406F0`. Main `3DF0` constructs the server and runs the
run loop. This resolves the earlier uncertainty: **LaunchdDaemon owns the
HAL server**. `Interface:1C7E0` / `1C820` are remote-client request paths.
Bootstrap/launch strings were inspected, not executed.

Server messages include:

- `OpLM`: allocate/connect a helper-side low-latency client;
- `ClLM`: disconnect/clear it;
- `SLLM`: decode the property-list payload containing
  `CoreAudioDeviceIDKey` and `ParameterDataKey`, then set parameters.

The generic interface also uses client/device-list/info/connect/disconnect
and parameter messages (`GtCI`, `GtDL`, `GtDI`, `Cnct`, `DCnt`, `GPrV`,
`RPrV`, `SPrM`). These are local IPC commands, **not console wire packets**.

**Multi-device caveat:** `Daemon:419C0 getDeviceFromAudioDeviceID:` ignores
the supplied ID and returns manager-array element zero, if present.
The field name alone does not establish per-device routing.
`17EB0 connectClient:` creates the engine as necessary and increments a
client count; `17E20 disconnectClient:` disables notifications/deletes the
engine when that count reaches zero. This is reference-counted helper state,
not demonstrated exclusive kernel ownership or authentication.

### Monitor enable and gain

The static chain now joins the prior HAL evidence:

```text
HAL direct-monitor property -> CFMessagePort SLLM
    -> LaunchdDaemon parameter decoding
    -> root module / host control
    -> kernel selector 504
    -> 003 register request
```

`Daemon:17B10` decodes the parameter payload; `35F04` handles special IDs
relative to the root's first ID, initialized to zero at `18910`:

| Parameter ID | Handler | Observed role |
| --- | --- | --- |
| -251 | `3E76C` | Cached low-latency mode enable |
| -250 | `3E16C` | Cached low-latency on/off |
| -249 | `3E506` | Monitor gain payload, guarded by cached state |

`3DBF0` combines cached mode/on-off values. `21E94 SendLLMState` converts
only state 1 to a value of 1, otherwise 0, byte-swaps it and requests a
four-byte write to **`FFFF:E0000124`**. This is a concrete direct-monitor
enable path, not merely a UI label, console MIDI command or analog gain.

`22226 SendLLMChannelGain` validates a packed bank/channel identifier:
upper 16 bits below 2, lower 16 bits below 18. Bank 0 chooses
**`E0000200`**, bank 1 **`E0000300`**. Each hardware channel occupies eight
bytes; two big-endian quad writes go to base + 8*channel and the next quad.
No unsupported stereo/destination interpretation is assigned to those two
positions.

`22066` maps channels 0..7 unchanged. In low-stream-count mode the remainder
are also unchanged; otherwise logical 8..15 become hardware 10..17 and
logical 16..17 become hardware 8..9. `21F1E` selects the low-count case
above 48 kHz or when hardware configuration equals 1.

`22142 Make003GainValue` computes amplitude `10^(dB/20)`, caps it at 4,
treats dB <= -999 as zero, multiplies by `0.25 * 8388608`, truncates and
shifts left eight. Unity 0 dB therefore yields numeric **`20000000`**
before big-endian conversion. These are **monitor gain words**, not analog
preamp gain or the audio sample-word transform.

### Kernel bridge and settings boundaries

`Daemon:49F80` constructs a 16-byte descriptor with four 32-bit fields:
operation, address space, low address, byte count.
Operation 1 passes descriptor/payload through `133A0` to **selector 504**;
operation 0 reads through `129C0` using **selector 505**. This matches the
previously recovered kernel `EntryDiceSetRequest` / `EntryDiceGetRequest`,
not selector 503 or the CoreMIDI shared queues.

A separate driver-request family uses selectors 8/9 and a different packed
header. Do not merge these descriptor formats. Authorization and exact
address-space semantics remain kernel responsibilities; no live arbitrary
register writes were attempted.

Other settings are standard CoreAudio/IORegistry adapters:

- `74F0`: nominal sample rate through CoreAudio `nsrt`;
- `72E0`: clock source through `csrc`, with enumerated-index validation
  at `14660`;
- `78F0` / `6FC0` / `49D18`: custom controls `HWsc`, `CVch`, `HWcf` and
  `IOAudioControlValue` updates.

Internal negative driver selectors for rate, clock, firmware, streaming and
configuration are **not** the root-module IDs -251/-250/-249 or positive
IOUserClient selectors. Not every setting is a raw selector-504 write.

The helper explicitly enumerates the 002/002Rack/003/003Rack FireWire family.
Its tables use vendor `A07E` with product values `00A30000`, `00A40000`,
`00AA0000`, `00AB0000` respectively. These observed `Model_ID` values
must not be replaced with the separate device-info metadata's model 1.
`Daemon:2B20 LoadFirmware:` is a success-returning stub; no new uploader
was established.

### Dependencies, coverage and verification

The daemon has 15 system/library load dependencies and the interface seven;
no additional proprietary load dependency was established. The interface's
`Panel/Bin/DeviceInterface.dylib` is its install-name identity, not proof
of a second missing file. The large shared framework is present in the
daemon itself, not evidence of a missing standalone library.

A complete control-panel **app bundle/resources** may help explain UI and
settings persistence. The standalone `Avid 003 Family` analyzed in section 1
is the MIDI plug-in executable, not proof the control-panel app was supplied.
App resources are not established prerequisites for this helper's monitor
bridge.

Broad inventories contain 20,356 daemon / 1,266 interface function records.
Targeted inspection exported 76 / 18 functions respectively.
Original-file verification checked **10,756 unique instruction addresses,
38,249 instruction bytes**, with zero mismatches, plus supported-device and
gain constants. Evidence: `helper003-research-report.txt`,
`helper003-byte-verification.json`, `helper003-verify.py`,
`helper003-daemon*/`, `helper003-interface*/`.

## 5. Connected boundaries, remaining evidence and implementation status

Established across these studies:

1. Windows DAE's authenticated 003 choice -> newer DAL variant query ->
   matching session/port ABI -> local queues -> FireWire class requests.
2. CoreMIDI endpoints -> mapped input/output memory -> kernel MIDI lifecycle
   and stream packetizer. Queue acceptance is not physical delivery.
3. HAL direct-monitor adapter -> actual daemon CFMessagePort server ->
   cached monitor state/gain -> selector 504/505 -> 003 register requests.
4. DHS's AFnd imports -> stem/channel-format infrastructure, with a
   supplied x64 versus required x86 compatibility gap.

Useful remaining inputs, ranked by the gap they close:

- Matching **003 Windows installation INF/catalog/filter stack information**:
  the 2012 SYS is now available; its provided PCI INF is insufficient.
- Complete **Avid 003 control-panel app bundle**, if investigating UI/preset
  persistence. The helper and MIDI binaries are already analyzed.
- Matching **32-bit AFnd.dll**, for the original DHS dependency; low transport
  priority. DigiTrace remains optional diagnostic evidence.
- Device-side firmware processor/role identification and runtime captures
  for unresolved state transitions, physical port naming and recovery.

No further proprietary DLL was established as mandatory behind the traced
transport. This is not "everything": full firmware semantics, multidevice
behavior, exact reset/error recovery, native display ownership and the
current audio-cut/distortion root cause remain unresolved.

Only research documentation changed. Installed build 46 and prepared build
47 remain unchanged. No binaries were launched, no hardware commands were
sent, and no runtime success or new working hardware control is claimed.
