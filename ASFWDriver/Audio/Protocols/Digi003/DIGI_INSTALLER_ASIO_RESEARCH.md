# Digi 003: co-installer and legacy Digi ASIO

Read-only interoperability investigation of the Desktop `digicoin.dll` and
`digiasio.dll`, following the [Console/ASIO study](CONSOLE_ASIO_RESEARCH.md).
Independent Ghidra projects `DigiCoin2012` and `DigiASIO2012` preserve the GUI
projects. No DLL was executed or installed and no hardware commands were sent.
Addresses below are preferred PE virtual addresses, qualified by module.

## 1. Exact inputs

| Input | Architecture / version | Size | SHA-256 |
| --- | --- | --- | --- |
| Desktop `digicoin.dll` | AMD64 / `10.3.0.28` | 14,848 | `fb8c6d0bf21ed72e2375d9abdf0c25cbe32ceb3278f8cd697a01ec842639c458` |
| Desktop `digiasio.dll` | x86 / `10.3.0.28` | 335,872 | `8ba1e8ce003d7e80d5e522157b8320b5005ccedd83270b02ec8c1d50137b1052` |

The Desktop Digi ASIO is **not** the CrossOver bottle's system32 copy.
That copy is AMD64, version `10.2.0.144`, 374,784 bytes, SHA-256
`aa432ae5440e1a40ac18aa706c4048cf109304fe4c5c2626e6e6f68d518286fd`.
Its implementation is not analyzed here. These binaries must not be silently
interchanged because their filenames match.

## 2. Co-installer: the suspected FireWire setup lead is ruled out

`Coin:020017F0 MboxCoInstaller` is the only PE export. It obtains the device
instance ID through `CM_Get_Device_IDA`, uppercases it and checks for:

```text
USB\VID_0DBA&PID_1000
USB\VID_0DBA&PID_3000&MI_01
USB\VID_0DBA&PID_4000&MI_01
```

If none matches, it returns without performing the driver-selection work.
In particular, a `1394\DIGIDESIGN&_003` device does not pass this gate.
This is stronger evidence than the co-installer's Mbox-oriented name.

For matching USB devices it acts on install function `17`:

- The pre-processing branch returns `E0000226`, requesting post-processing.
- In post-processing it enumerates compatible drivers.
- It selects the first candidate whose manufacturer contains `Digidesign`.
- Other candidates have their driver-install flags set to `800`.

These branches and values are confirmed in instructions at
`020018E4`, `020018EE`, `0200194A`, `0200197B` and `020019B4`.
The flag assignment is a driver-selection operation, not a service-start or
FireWire transport request.

The DLL imports Windows SetupAPI, kernel32 and ntdll only. Its reachable
co-installer path does not install a DAL/AVID003 bridge, open DAL0, register
an UpperFilters/LowerFilters connection, or send console commands.
The fact that the DAL INF registers this class co-installer does **not**
establish that it operates on every device handled by that media class.
It is no longer a priority lead for the missing 003/DAL installation story.

## 3. Digi ASIO: a separate DirectIO-backed host adapter

This is a real ASIO implementation registered as `ASIO Avid Driver`
(`DigiASIO:10002250`), not the later `Avid00_Asio` private-KS implementation.

### The decisive dependency is delay-loaded

The ordinary import table contains only Windows libraries, but the PE
**delay-import directory** requests:

- **29 exact decorated functions from `DirectIO.dll`**;
- **3 from `DHS.dll`**: `_DHS_AddCallback@4`,
  `_DHS_RemoveCallback@4`, `_DHS_DoHardwareSetup@16`.

The DirectIO API covers initialization/device enumeration, device type/options,
rate and peripheral properties, acquire/release, stream format/buffer access,
monitor mixing, callback registration, prime/deprime and start/stop.
Ordinary imports alone would have missed the actual audio backend.

`10006490` implements the delay-load notification/search helper.
`10006F70` queries the default value of
`HKLM\Software\Avid\Audio\DirectIO32`. A fallback at `10006CD0` searches Pro
Tools application paths and derives the executable directory.
This explains how DirectIO/DHS can reside beside Pro Tools rather than in
the ASIO DLL's directory.

No direct `DeviceIoControl` import, DAL0 device-open path or Console private
KS property dispatcher was established in this DLL. The proved boundary is
**ASIO -> DirectIO**, not yet **ASIO -> DirectIO -> DAL0**.
The latter requires tracing the matching DirectIO implementation.

### The 003 path is code-qualified

`10001940` enumerates device types for the setup UI. Original-byte decoding
of its switch maps type `17` to the `Digi003` display-name branch at
`10001A08`. The type-`17` channel-name table used by `10003D90` resolves to
003 Mic/Line, ADAT and S/PDIF labels.
Some Ghidra table labels borrow a neighboring string's name; those labels
must not override the actual indexed pointer values.

`10002590` selects a device from the DirectIO discovery mask, rejecting
options with bit `100000` set. The meaning of that bit was not recovered
here. Device enumeration is not proof that a connected 003 was tested.

### Stream lifecycle and audio callback

The ASIO vtable at `1003AD9C` was decoded to qualify method roles:

| Operation | Digi ASIO path |
| --- | --- |
| Initialize | `100044B0` -> `_IODriverInit@0`; continuation queries device type, buffer limits and options |
| Acquire/setup | `10005270` sets sample rate, acquires requested buffer frames, checks returned count, enables streams, sets formats and obtains DirectIO buffers |
| Create host buffers | `100058B0` assigns channel halves and registers `_IODriverSetAudioCallbackProc@12` |
| Start | `100062E0` validates clock state, then calls `_IODriverPrime@0` followed by `_IODriverStart@0` |
| Stop | `10002960` calls `_IODriverStop@0`, then `_IODriverDePrime@0` |
| Release | `10003C00` clears stream pointers and calls `_IODriverReleaseDevice@4` |

Stream enumeration in the acquisition path starts at 1. Host-buffer setup
uses the negotiated format/bytes-per-sample rather than proving a fixed
FireWire slot encoding. The source contains format fallbacks and shared
silence buffers; neither establishes 003 wire scaling or packet cadence.

The callback pointer at `10042030` leads through thunk `1000118B` to
`10007660`. It dispatches ordinary ASIO buffer-switch or time-info callbacks,
tracks alternating buffer halves, advances host sample position and counts
nonzero callback-status cases. It can request a host reset when a pending
reconfiguration flag is set. This is not a decoded FireWire error taxonomy.

### New logical clock/property crosswalk

`10004C70 getClockSources` exposes the following entries for device type `17`
when host-side clock control is enabled and caller capacity is sufficient.
`10003070 setClockSource` translates those entries into DirectIO peripheral
properties on peripheral index 0:

| ASIO index | UI label | Property `03` | Property `02` |
| --- | --- | --- | --- |
| 0 | Internal | Not written for type `17` in this branch | `0` |
| 1 | S/PDIF | `0` | `3` |
| 2 | ADAT | `0` | `4` |
| 3 | Optical S/PDIF | `1` | `3` |
| 4 | Word Clock | `0` | `0C` |

These are **logical DirectIO property values**, not device register values.
For example, Word Clock `0C` here must not replace the macOS hardware
clock-selector value `3` recovered in the kernel study.
Readback `10002EE0` uses properties `03`/`02`; not every setter value has a
separate readback case, so complete round-trip semantics remain unresolved.

`10005EC0` performs bounded pre-start validation for external clocking.
Status comes from DirectIO peripheral property `2F` through `10004F90`,
with caching/retries and normalization at `10003380`. The code requires the
reported rate to match the requested rate and a valid status field.
The raw device meaning of every status word still requires DirectIO tracing.
Rate-change path `10004B20` can release acquisition and request host reset
rather than silently changing a live stream.

### Monitoring and hardware setup

`10004340` translates the ASIO input-monitor request into two
`_IODriverSetMonitorMixerGain@28` calls per input (left/right output),
then `_IODriverSetMonitorMixerBank@8`. Gain/pan handling is above the
hardware layer; the final register coefficient packing is not present at
this boundary.

DHS is a concrete hardware-setup dependency. The regular delay-import path
uses the four-argument `_DHS_DoHardwareSetup@16`; a separate acquisition-error
fallback at `10003760` dynamically searches for the older
`_DHS_DoHardwareSetup@12`. These are distinct compatibility paths, not
interchangeable signatures. The supplied DHS exports the `@16` entry.

## 4. Matching backend located; subsequent trace

A matching-architecture DirectIO was initially found inside the bottle:

```text
drive_c/Program Files (x86)/Avid/Pro Tools/DirectIO.dll
```

It is x86, version `10.3.0.28`, SHA-256
`113fb9452a2763d0eb00b7167b8f332182c39e3e9379a9f7f229510372075074`.
**All 29 exact DirectIO delay imports are exported by this file.**
The adjacent x86 DHS is the previously analyzed original, SHA-256
`b4d2744946e88c7196cb53f4dce420c209d86cefd57ead42c38a4ffb08a2bb6c`;
all three delayed DHS imports match.
Symbol matching does not claim a successful runtime load.

The other DirectIO under `Program Files/Avid/Pro Tools` is AMD64 and must
not be substituted into this x86 chain. Only its PE identity/exports were
inspected in this original study.

The byte-identical file is now on the Desktop as `DirectIO32.dll`; its
former bottle path is absent. The subsequent
[DirectIO implementation trace](DIRECTIO_RESEARCH.md) authenticates the
003-aware Hedges -> DSI/DAL backend and connects these logical clock and
monitor APIs to the same register family recovered on macOS.

## 5. Verification and implementation limits

`verify-digicoin-asio.py`, retained with private session evidence, checks:

- Original hashes and file versions.
- All exported instruction bytes: **1,625** unique co-installer instruction
  addresses and **44,959** Digi ASIO addresses.
- USB hardware gates, co-installer branch/flag constants.
- Delay-import directory and exact DirectIO/DHS export-name compatibility.
- The actual 003 device-type branch, channel-label pointer and callback thunk.

All 24 discovered co-installer and 802 Digi ASIO nonexternal/nonthunk
function bodies exported by the script decompiled. Much of the latter is
runtime/library code; this is not exhaustive semantic coverage. Optimized
function fragments and inferred signatures were not treated as a source ABI.

No production code, installed build 46 or staged build 47 was changed.
These results do not establish a complete DAL/Console relationship, firmware
protocol or audio-cut/distortion root cause.
