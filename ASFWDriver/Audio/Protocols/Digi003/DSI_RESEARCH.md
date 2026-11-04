# DSI.dll: hardware-engine and firmware research

Investigated 2026-10-24. This is read-only interoperability research on the
owner-provided binary. No DLL entry points, updater, hardware commands or
firmware writes were executed. Build 47 and the installed driver are unchanged.

## 1. Identity and coverage

| Property | Value |
| --- | --- |
| Module / image base | `DSI.dll` / `10000000` |
| Architecture | Windows PE, x86 little-endian, 32-bit |
| SHA-256 | `121dcf4817421503fba53bba443f6b078c784c867363d1486de01780e6cb8907` |
| Ghidra function inventory | 9,153 entries, including 176 external functions |
| PE imports / exports | 183 import entries / 454 named exports |
| Defined-string inventory | 1,267 entries, including export names |
| Independent class evidence | 285 named virtual tables; 1,797 selected functions decompiled |

All function pages and defined strings were inventoried. Critical paths were
traced for initialization/enumeration, both streaming APIs, buffer flushing,
DAL delegation, peripheral rate/gain access, FPGA serial, firmware selection,
file loading, integrity checking and transfer dispatch. The separate headless
project leaves the original GUI analysis untouched.

This is **not a claim that all 9,153 functions have been individually understood**.
Decompiler output is evidence to cross-check, not source to copy. Several
inferred signatures are incomplete, especially functions returning status in AX
and functions using nonstandard register arguments.

**Main result:** DSI exposes important hardware abstractions, but the concrete
engine and updater paths recovered here belong to other Avid card families.
No traced path yet establishes a Digi 003 FireWire transport implementation.
The next strongest dependency is `DigiPlatformSupport.dll`, not an invented
missing surface-codec DLL.

## 2. Confirmed hardware-abstraction boundary

The complete direct-import DLL set is:

```text
ADVAPI32.dll, DigiPlatformSupport.dll, KERNEL32.dll, MSVCP80.dll,
MSVCR80.dll, USER32.dll, VERSION.dll, WINMM.dll
```

`DigiPlatformSupport.dll` supplies `gPSHardware`, `gPSCPUTime`, `gPSThread`,
initialization/termination, scheduling privileges, trace and MD5 services.
Its 19 import entries must not be confused with the smaller count obtained by
grouping Ghidra's imports by C++ namespace.

The `gPSHardware` import pointer is at `DSI.dll:100AF044`. Observed virtual
method byte offsets on the imported hardware object are:

| Offset | DSI caller | Observed role |
| --- | --- | --- |
| `00` | `10011540` | Hardware-module initialization; failure maps to low-word `FBB1` |
| `20` | `_DsiCallDal@20`, `100150B0` | Forward DAL request; nonzero platform result maps to `FFFFFBA5` |
| `3C` | `1000BE10` | Obtain device count and descriptor array |
| `44` | `_DsiGetDalHandle@4`, `10015270` | Obtain underlying handle; null maps to `-1115` |

These are x86 vtable offsets, **not FireWire register offsets or command IDs**.
The DAL call forwards four values plus the address of the fifth stack argument;
the decompiler displays only four declared arguments. Its `RET 14h` confirms
the five-argument exported ABI. Do not reproduce the incomplete C signature.

DSI does not directly import `DeviceIoControl`. That does not mean the kernel
interface is absent: the confirmed calls above cross into another module.
DSI's standalone `CreateFileW` helper at `10014B50` has a `DAL` name fragment,
but no callers were found in the current analysis. It does not establish a
live 003-specific device path or identify a kernel-driver filename.

### Initialization, enumeration and teardown

- `_InitSADriver@0` at `10009750` reference-counts initialization and caches its
  low-word status. Repeated calls do not repeat the entire initialization chain.
- `10014AB0` obtains DSI version information, initializes platform support and
  requests thread-scheduling privileges.
- `1000BE10` enumerates platform descriptors, then merges descriptors supplied
  by registered `CDeviceAddition` objects. Descriptor stride is `44h` bytes.
- Registration at `1000BDD0` is bounded to eight additional providers. These
  objects are not evidence of eight dynamically loaded DLLs.
- `1000CC90` checks FPGA-update requirements before constructing and
  initializing card handlers; later it invokes additional-provider setup.
- `_UnInitSADriver@4` at `10009840` decrements the count, optionally forces the
  final release, tears subsystems down and terminates platform support last.

Useful implementation lesson: separate module lifetime, device discovery,
hardware qualification and stream lifetime. These observations do not justify
copying DSI's error handling or running its initializer against hardware.

## 3. Two streaming APIs, with different meanings

### Newer IDhmIsochEngine API

| Export | DSI entry |
| --- | --- |
| Get number, unfiltered / filtered | `1009A0F0` / `1009A100` |
| Get one engine | `1009A180` |
| Get engines, unfiltered / filtered | `1009A1E0` / `1009A250` |
| Start / stop streaming | `1009A2F0` / `1009A3B0` |

Start is two-stage:

1. Invoke each requested engine's method at vtable offset `A4h`; stop at the
   first nonzero status.
2. Call `gPSCPUTime` method `04h` with arguments `(300, 0)`.
3. Enable via method `ACh`: either each requested engine, or engine zero,
   depending on the first engine's method `08h` result.

The unit/meaning of `(300, 0)` is not established without platform support.
It is not a recovered 300-ms 003 startup delay.

Stop disables via `ACh` first, invokes each requested engine's `A8h` teardown
until an error, then calls a separate manager method. The exact hardware
semantics of these interface slots require the concrete engine class.

The recovered implementation is `CDhmBerlinIsochEngine`, virtual table
`100B062C`; slots `A4h/A8h/ACh` resolve to `1003F7E0`, `1003F8C0` and
`1003F2F0`. `CBerlinCard` initialization at `1004E660` reaches registration
at `1004E480`, which constructs two such engines. Ring objects are created
through `CDhmBerlinIsochRingFactory`.

Its enable method updates bits `100h` or `200h` in a card-interface value,
depending on engine type. These are **not authenticated Digi 003 stream bits**.
Neither the class name nor the word "isoch" proves IEEE-1394 transport.
This module also explicitly identifies HD Native/HD Native Thunderbolt in
`CGreenCard`'s name method at `1004FAC0`.

### Older DsiIsoc / stream-memory API

`_DsiGetStreamMemory@40` (`10011390`), `_DsiIsocPrime@28` (`10011420`),
`_DsiIsocStart@8` (`10011460`) and `_DsiFlushHardwareBuffers@0` (`100151D0`)
forward through the object pointer at `100D7B1C`.

The inspected Berlin and Green initialization paths assign this pointer to a
static `CHostHardwareSystem` object at `100D4250`, whose vtable is `100AF824`.
Its prime, start and flush methods (`1000F490`, `1000F4A0`, `1000F4E0`) simply
return zero. They do not perform device I/O in that configuration.

Thus an exported function with a promising name may be a compatibility
placeholder for one device family. Calling "flush" successfully is not proof
that a stream or hardware FIFO was flushed. Other configurations must be
traced separately rather than assuming these no-op methods apply universally.

## 4. Rate and gain: no recovered 003 distortion fix

- `_SetSampleRate@8` at `10011FD0` obtains a peripheral object and invokes its
  method at `30h`. A missing peripheral returns low-word `FFFA`. This wrapper
  contains no 003 rate-register sequence or clock-settle policy.
- `_SetInputLevel@8` at `10012280` is an unsupported stub: low-word `FFFF`,
  then return (`OR AX,FFFFh; RET 8`). `_DsiSetInputLevel@8` at `10006C80`
  jumps to that same stub. Both paths were checked against the original bytes.
- Other peripheral state/value and mute operations serve abstract peripherals
  and TDM/HD code. Their presence does not establish remote control of the
  003's analog preamps, monitor path or digital attenuation.

No evidence here establishes clipping headroom, PCM scaling, a keepalive,
DBC-zero handling or the cause of the observed audio cuts. Do not change the
existing [register model](Digi003Registers.hpp), sample conversion or restart
policy based on the Berlin implementation or these legacy export names.

## 5. Firmware and FPGA paths: real, but not the 003 updater

The exported check (`1000CA70`) and perform (`1000CE40`) functions are separate.
Checking classifies installed/available versions; performing selects matching
devices and invokes the file/transfer path with progress callbacks.
`DontForceCardFPGAUpdate` is an observed startup option, not an ASFW setting.

Strong device-family evidence:

- Descriptor extraction at `100992B0` requires vendor `11AFh` and device
  `EF70h`, `EF80h` or `EF88h`, with additional layout checks.
- Dispatcher `1009A020` selects families `D200h`, `D300h`, `D400h`, `D700h`
  using `descriptor & FF00h`.
- `10099CE0` selects D400-family metadata from 33 records of `1Ch` bytes.
  `10099E80` selects D700 metadata from a separate two-record table.
- The original PE bytes confirm named D400/D700 descriptor pointers, rather
  than relying on absent direct string xrefs.

Observed filenames:

```text
TophatFPGA_d200.bin
RitzFPGA_d301.bin
RitzFPGA_d302.bin
ProToolsNative_FW_d400.bin
BowmanFPGA_D700.bin
BowmanOnHDN_FW_D700.bin
```

`1000C5C0` opens the selected file read-only, reads it into a buffer and passes
it to `10099950`. That function conditionally skips a `20h`-byte header when
the DWORD at offset four is `6D656174h`, computes MD5 over the remaining bytes
when an expected digest is supplied, and only proceeds after a match.
Transfer then uses a mapped card window and a device-dependent bank offset;
it is not the recovered native surface SysEx channel.

This establishes a concrete reason **not** to treat these files as 003
firmware. It does not identify or consume the three CODE images from
`003.dll.rsr`. Their processor and Console/Rack/boot-stage roles remain open.
No flash procedure or updater is enabled by this research.

## 6. FPGA serial is not automatically surface MIDI

The `Dhm_FPGAS_*` exports cover open/close, asynchronous-port configuration,
queued receive/transmit, status, abort, purge and disconnect handling.
The Berlin constructor at `10007F60` dynamically checks for `CBerlinCard`
and obtains its FPGA serial controller before creating/reusing
`COnFPGASerial`. The generic creator is at `10008070`.

These are real additional features of DSI, but no traced link connects them
to the 003's ring/meter/LCD protocol, physical MIDI sockets or ownership
transition. Do not send FPGA-serial commands down the existing surface queue.

## 7. Exact next files and priorities

| Priority | File | Evidence / bounded objective |
| --- | --- | --- |
| First | `DigiPlatformSupport.dll` | Direct import; resolve `gPSHardware` enumeration, DAL calls and underlying driver communication, plus the CPU-time method. Already present in the owner's supplied binary folder. |
| Next | `DAE.dll` | Already present. Follow callers of both streaming APIs and the host-supplied surface MIDI callback; determine which engine/backend actually serves the 003. |
| Parallel 003-specific lead | Actual 002/003 driver `.sys` files **with their INF**, or the corresponding original macOS driver/plugin | Needed to authenticate device binding and reach FireWire, clock, firmware and control-stream operations. DSI alone does not reveal the correct filename. |
| Device-side lead | Extracted `003.dll.rsr` CODE images | Existing firmware candidates; establish processor and runtime loader before importing as executable code. |
| Surface text | `CFnd.dll` and `003_Resource*.dll` | Existing proven localization/glyph path, independent of DSI. |
| Low | `DigiTrace.dll` | DSI's only observed named-procedure loader (`10006480`) resolves trace functions, not a new surface codec. |

An installer-scoped search did not find `DigiPlatformSupport.dll` beside this
DSI copy. Use the supplied copy as the next lead, verify its identity/version,
and do not silently assume cross-release compatibility.
The same installer contains `DAE/Controllers/Digi002.dll` and its RSR; these
are optional comparative personality evidence, not confirmed DSI dependencies
or replacements for a 003 kernel driver.

DSI's other loader (`10093320`, via `10093520`) uses `LoadLibraryExW` with
flag `2` for resource/data loading. No named additional protocol library was
resolved through that path. Do not request every nearby DLL based on its name.
`DigiNet.inf` remains the previously identified Ethernet lead, not the desired
003 FireWire driver manifest.

## 8. Verification and remaining boundary

Evidence retained locally includes full inventories, 454 named exports plus
Ghidra's separate `entry` item, exact PE
import slots, class/slot maps, selected decompilation, call/xref records and
critical instruction listings. Hash and PE-level checks tie this report to
the exact original binary. The final offline check passed for all 454 named
exports, 177 listed instructions, 3,733 virtual-table slots, 35 firmware
metadata records and 32 local Markdown links across the related reports.
The installed build 46 and prepared build 47 driver hashes still match their
previously recorded identities. No audio or hardware test was performed.

Addresses above are all **DSI-qualified** and must
not be applied to `003.dll` or HWC, whose image bases differ.

No production code was changed. This research adds a dependency map and
eliminates misleading generic/HD paths; it does not add new qualified 003
wire commands, fix audio cuts/distortion, or claim full protocol recovery.
Continue with the confirmed platform boundary and a device-authenticated
transport before implementing lower-level behavior.

### Follow-up: platform and DAE now analyzed

The [platform/DAE report](PLATFORM_DAE_RESEARCH.md) resolves the hardware
boundary to `DeviceIoControl` on `\\.\DAL0`, authenticates DAE's type `17h`
as 003 through its original resources, and traces a port-seven system-display
path. It also resolves the previously ambiguous `(300, 0)` interval as a
300-microsecond busy wait in that engine path, not a 300-ms sleep.
Kernel packetization, ownership rules and audio-cut causes remain unresolved.

See the [native protocol reference](NATIVE_PROTOCOL.md) for already recovered
surface packets and the [external dependency report](EXTERNAL_DEPENDENCIES.md)
for resource-image provenance and earlier module identities.
