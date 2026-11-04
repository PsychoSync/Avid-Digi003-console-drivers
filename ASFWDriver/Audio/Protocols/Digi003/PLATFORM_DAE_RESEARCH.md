# Platform support and DAE: confirmed 003 host-to-driver path

Investigated 2026-10-24 after the [DSI investigation](DSI_RESEARCH.md).
All work was read-only analysis of owner-provided binaries in Ghidra.
No legacy entry point, hardware command, updater or driver activation was run.

## 1. Main findings

This pass reaches an **authenticated 003 path**, rather than merely following
functions with promising names:

1. DAE's device metadata maps type `17h` to resource string **003**.
2. The Windows Hedges backend can select that type through a DAL query.
3. Its control/MIDI operations reach DSI, then platform support, then Windows
   `DeviceIoControl` on `\\.\DAL0`.
4. A DAE display-text routine has a type-`17h` branch that writes all sixteen
   LCD cells through logical port **7**.
5. That routine uses a **different source/domain byte** from the already
   recovered native-personality display sender: `00`, not `02`.

This is useful new evidence for ownership/system-text behavior and lower-level
routing. It does not establish the final FireWire packetizer, provide a safe
ownership-switch command, or explain the audio cuts.

## 2. Exact binary identities and coverage

| Property | DigiPlatformSupport.dll | DAE.dll |
| --- | --- | --- |
| Image base | `10000000` | `62000000` |
| Architecture | Windows x86 LE, 32-bit | Windows x86 LE, 32-bit |
| SHA-256 | `7cc76a9ea2f1f9faad569f1ff81bdf5f2dde21d69b86a423fbc2a5d5ca3323a7` | `6b2991a150a8acccb0b7955040cd58e32b33b7f7078f84ab1d5ccb6483eae774` |
| Ghidra function inventory | 982 | 37,006 |
| PE import entries / named exports | 178 / 114 | 1,001 / 1,122 |
| Defined string inventory | 698 | 6,312 |
| Named virtual tables / scanned slot entries | 82 / 554 | 564 / 30,274 |
| Distinct selected decompilation addresses retained | 363 | 1,453 |

Counts include external functions, thunks and shared/adjacent virtual methods;
they are not counts of independently understood hardware features.
Inventories cover both whole modules, with detailed tracing focused on the
hardware boundary, device selection, streaming and MIDI/display paths.
This is not a claim that all 37,006 DAE functions have been individually read.
Separate headless projects preserve the user's GUI analysis.

Addresses in this report are module-qualified. Platform support and DSI both
use base `10000000`; their addresses are **not interchangeable**.
Do not transfer offsets between releases without matching hashes.

## 3. Platform support resolves DSI's driver boundary

### Hardware object and device handle

`DigiPlatformSupport.dll:10012060` constructs the hardware implementation and
sets exported `gPSHardware` at `10035B20`. The constructor at `100118B0` installs
primary vtable `1001D3A4` and a separate thread-interface vtable at object `+4`.
This distinction matters: the two interfaces have different slot numbering.

The primary interface resolves DSI's previously identified calls:

| Byte offset | Platform implementation | Observed behavior |
| --- | --- | --- |
| `00` | `10010A30` | Initialize hardware support and obtain driver-backed allocation information |
| `20` | `10011EC0` | Synchronous `DeviceIoControl` wrapper |
| `3C` | `100110B0` | Enumerate/map device descriptors |
| `44` | `100114A0` | Open underlying DAL device |

The handle opener formats `\\.\%s%d` with the exact ASCII fragment `DAL` and
index zero, giving **`\\.\DAL0`**. It requests read/write access, shared
read/write, `OPEN_EXISTING`, and normal file attributes. The wrapper lazily
opens/caches this handle and passes input/output buffers to `DeviceIoControl`
with no overlapped-I/O object.

That completes the observed call chain:

```text
DAE Hedges operation
  -> DSI!_DsiCallDal@20
  -> DigiPlatformSupport!gPSHardware, primary method +20h
  -> DeviceIoControl(handle for \\.\DAL0, IOCTL, ...)
```

These IOCTLs are **Windows host-driver ABI**, not native MIDI messages,
FireWire register offsets or commands to transmit directly to the 003.
Their kernel implementations remain outside these DLLs.

### Enumeration and mapped memory

Platform enumeration at `100110B0`:

- Queries count with `8000200Ch`; rejects counts above `80h`.
- Reads `140h`-byte driver records with `80002008h`.
- Produces `44h`-byte descriptors, matching DSI's independently recovered stride.
- Uses `80002020h` to obtain mapped regions for applicable resources.
- Caches the count and converted descriptors.

The platform allocation path at `100119F0` uses `80002018h` and rounds requested
size up to a 4-KiB boundary. Release uses `8000201Ch`. This establishes a
driver-backed allocation/mapping interface; it does not reveal the 003's
isochronous wire format or prove which mapping contains a FireWire register.

### Kernel service lead, with a filename limitation

Platform routines `10011C10` and `10011E10` use:

```text
System\CurrentControlSet\Services\dalwdmservice\
NPPAllocation
```

This is a concrete **service name**, stronger than guessing from filenames.
It does not itself establish a filename such as `dalwdm.sys`, nor prove that
this service alone supplies all 003 functionality. Obtain the service's
`ImagePath`, matching SYS files and INF device bindings from the same Windows
driver package before attributing kernel commands to a particular file.

### The previously ambiguous delay is now resolved

DSI's engine-start call to `gPSCPUTime` method `04h` with `(300, 0)` resolves
to platform function `1000F480`, vtable `1001D1BC`.
The implementation reads `QueryPerformanceCounter`, converts the 64-bit
interval using counter frequency and divisor **1,000,000**, then busy-waits
until the target count is exceeded. Frequency initialization is at `1000F9E0`.

Thus this is a nominal **300-microsecond busy wait**, not a 300-ms sleep.
It belongs to the previously traced DSI engine-start path, not a newly proven
003 startup requirement. Do not add a busy wait to ASFW's realtime callbacks.
Assembly was necessary: Ghidra's inferred C signature omits the interval.

## 4. DAE's 003 identification is independently authenticated

DAE's type-to-name lookup at `620F73A0` scans `24h`-byte metadata records
starting at `62417BD0`. The original PE resource table supplies the names:

| Device type | Metadata record | String resource ID | Name |
| --- | --- | --- | --- |
| `14h` | `62417BD0` | 9039 | Digi 002 |
| `15h` | `62417BF4` | 9040 | D-Show \| FWx |
| `17h` | `62418104` | 9035 | 003 |

This avoids the misleading assumption that every Hedges variant is a 003 or
that the adjacent enum is necessarily a Rack variant.

`CHedgesDeviceWindows` type query at `620B1F10` initially chooses `14h/15h`
from its variant flag. For the non-`15h` variant it issues DAL query
`8000219Ch`: a returned value of **1** selects `14h`; another value selects
`17h`. This result was checked in instructions because the decompiler's local
variables incorrectly suggest a constant result.

The Windows Hedges creator at `620B2EC0` queries availability using
`80002140h` and `800020A4h`, then constructs the appropriate backend.
DAE's general DirectIO initialization at `620C27E0` initializes DSI and
registers its client; discovery at `620C3270` also invokes registered external
device creators. This is not an ASIO-only implementation.

## 5. Hedges streaming/control lifecycle and MIDI routing

The authenticated backend uses a distinct DAL command family, rather than
necessarily relying on DSI's legacy compatibility `IsocStart` methods.

| DAE function | IOCTL | Observed operation |
| --- | --- | --- |
| `620B2FD0` | `800020A8h` | Create/configure backend session; request/reply size `150h` |
| `620B32F0` | `800020ACh` | Release session |
| `620B3390` | `800020B4h` | Start; mark local running state only after successful call |
| `620B3430` | `800020B8h` | Clear running state, service eight logical ports, then stop |
| `620B34C0` | `800020BCh` | Open/acquire a logical MIDI/control port |
| `620B3870` | `800020C0h` | Submit bytes for an acquired port |
| `620B3710` | `800020C8h` | Close/release port and shut down its worker |
| `620B3680` | `800020CCh` | Port cancellation/purge path |

The constants are read from `DAE.dll:62415E18..62415E4C`, not guessed from
export names. Session creation includes two sets of eighteen channel
descriptors and rate/buffer-related fields. The full structure layout is not
reconstructed well enough to publish as an ABI header.

The send method requires:

- A valid/open device state.
- A nonzero backend-session handle pair.
- Local running state.
- An acquired logical port object.

It serializes access through that port's critical section and builds a
`18h`-byte host-driver request containing session, port and buffer metadata.
This supports separating device ownership, streaming state and port lifetime
in our model. It does **not** prove all firmware modes require audio playback
before accepting control traffic.

Public DAE MIDI entry points:

| Export thunk | Actual body | Role |
| --- | --- | --- |
| `6200F713` | `620E2F80` | `_IODriverAcquireMIDIPort@8` |
| `6200B505` | `620E3160` | `_IODriverSendMIDIMessage@16` |
| `62008BCF` | `620E3210` | `_IODriverSendMIDISysex@24` |
| `6201627F` | `620E32D0` | `_IODriverSetRecvMIDICallback@16` |

Send wrappers resolve the device, check capability bit `2000h`, and dispatch
through virtual methods `214h/218h`. For Hedges, `214h` reaches `620B3870`;
`218h` at `620B21C0` wraps that submission and invokes a supplied completion
callback. A callback after submission is **not hardware execution/readback**.
The disassembly confirms four/six exported arguments; decompiled signatures
and some pointer types are unreliable.

The host-supplied callback from the HWC personality framework has not yet been
connected end-to-end to these exports. The matching transport capabilities
and the system-text call establish a backend path, not that final callback
installation.

## 6. Newly recovered 003 system-display path

`DAE.dll:620B1090` obtains device type and, for `17h` (003), sends a sequence
of fixed 15-byte display messages through logical **port 7**:

```text
F0 13 00 40 address writeMask 00 d0 d1 d2 d3 d4 d5 d6 F7
```

Observed behavior:

- Two rows, eight cells each; addresses `00..07` and `10..17`.
- Sequential source characters, padding exhausted text with spaces.
- Normally seven characters per cell and write mask `7F`.
- For the last cell of each row, six characters and write mask `7E`.
  The seventh payload byte is not rewritten for that cell. Do not treat it
  as meaningful new data or copy stale stack bytes into our implementation.
- The routine checks whether port 7 is already acquired; if not, it acquires
  it and later performs port cleanup/release.

This is a legacy backend's logical port identifier. It is not an instruction
to use `--port 7` in ASFW's tools or assume identical user-facing port numbering.

The packet constructor and its type check were instruction-checked, including
the `00` byte, mask selection, 15-byte length and port-seven argument.

**Keep this distinct from native-personality feedback:**

```text
Previously recovered native LCD: F0 13 02 40 ...
Newly recovered DAE system text: F0 13 00 40 ...
```

Do not replace `02` with `00` in existing feedback encoders or automatically
transmit the new form. The exact ownership/priority rules, hardware effect
of partial masks and interaction with native text are not yet qualified.
The binary provides a strong system/host-status display lead, not proof that
the differing byte alone switches ownership or fixes interrupted displays.
No new hardware probe was made.

## 7. Other backends and misleading leads

- DAE's modern DSI engine list/start/stop callers are at
  `620A1270`, `6209DE40` and `6209DF00`; these remain separate from the
  authenticated Hedges DAL family.
- `dgfwdio.dll` and `digifw.sys` occur in an M-Audio/ASIO enumeration path
  (`620EF660`, reached from `620F1BF0`). The DLL is loaded through
  `DllGetClassObject`. Their FireWire-sounding names are **not** sufficient
  reason to prioritize them for the 003.
- DAE's dynamically resolved `DigiTrace.dll` interface remains diagnostic.
- Platform support dynamically uses `imagehlp.dll` for symbol diagnostics and
  `ntdll.dll` for thread-information APIs; these are not missing proprietary
  surface codecs.
- DAE can dynamically resolve DHS setup-dialog functions. `DHS.dll` is useful
  for hardware-settings UI/control meanings, but is lower priority than the
  kernel layer for packetization and transport faults.

## 8. Next files and useful implementation consequences

**Subsequent investigation:** the [kernel/settings report](KERNEL_SETTINGS_RESEARCH.md)
now covers the supplied macOS kext, bundled HAL, and historical Windows DAL
driver. The 2004 INF resolves `dalwdmservice` to `dalwdm.sys` for that package,
but its Digi 002-era SYS does not implement the later 003-identification query.
The Windows priority below therefore means a **003-capable, version-matched**
package, not another copy of the supplied old SYS.

The later [bridge study](USERSPACE_BRIDGE_RESEARCH.md) now verifies that
the newly supplied 2012 AMD64 DAL implements the query and matching ABI.
It also refines `800020CC` from earlier cancel/purge shorthand to a bounded
transmit-queue-drain wait, not a physical-delivery acknowledgement.

### Highest-value next evidence

1. **The kernel driver behind `dalwdmservice` / `\\.\DAL0`, with its INF and
   service ImagePath.** Follow the now-known IOCTLs and authenticate 003 device
   binding. Do not assume an exact SYS filename from the service name.
2. **The original macOS `Avid00Family` executable.** The installed copy exists
   at `/Library/Extensions/Avid00Family.kext/Contents/MacOS/Avid00Family`.
   Its plist names personality `com_digidesign_003AudioDevice`, bundle
   `com.avid.driver.firewire.00family`, version `11.2.1`.
   Binary SHA-256:
   `1b39bc9ce7838b7bd2a3e323f77526b1ca48411635f60d8cabc0ff17b3b26a6f`.
   This is a different platform/release; use it for corroboration, not
   interchangeable Windows offsets. Earlier project work has already
   inspected parts of this driver; the new IOCTL/port/session model gives
   more focused follow-up questions.
3. **DHS.dll**, if extending hardware setup semantics; or the existing
   `003.dll.rsr` CODE payloads for device-side behavior after CPU identification.
   Neither should be mistaken for a substitute for the kernel transport.

### For ASFW

- Preserve separate stream/session, logical-port and control-queue state.
- Distinguish accepted bytes, completion callbacks, actual drain and physical
  state. Repaint policy should not conceal a stream failure.
- Keep native-personality text and newly found system text as distinct,
  unqualified domains.
- Do not copy Windows IOCTL layouts or busy waits into the DriverKit driver.
- Do not change sample scaling, gains, DBC validation or restart policy on
  this evidence. No clipping threshold or audio-cut root cause was recovered.

Only research documentation changed in the project. No new wire command was
enabled and no installed/prepared driver was modified.

## 9. Offline verification

The final binary-backed check passed for both module hashes, PE import/export
counts, all 30,828 scanned virtual-table slots and 7,614 distinct instruction
records across the two modules. It also independently parsed the original
device-name resources, checked the type table and key display/IOCTL constants,
resolved exported MIDI jump thunks, and validated 37 local Markdown links.

The installed build 46 and prepared build 47 driver hashes still match their
previously recorded identities. No audio/hardware validation was performed;
this pass changes documentation only and does not require a driver rebuild.
