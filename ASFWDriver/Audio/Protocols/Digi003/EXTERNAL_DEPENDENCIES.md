# Digi 003: external reverse-engineering leads

Investigated 2026-10-23, updated 2026-10-25 after the Mac host investigation.
This is an evidence-based load list, not a claim that every dependency contains
003-specific code. No firmware was uploaded and no hardware commands were sent.
The supplied DSI, platform-support, DAE, DHS and kernel modules have now been
investigated, with device/version applicability qualified below.
Headless and read-only GUI inspection leave the user's analysis unchanged.

The [DSI research report](DSI_RESEARCH.md) records the confirmed platform/DAL
boundary, streaming compatibility stubs and non-003 firmware paths.
Platform support and DAE have since been analyzed in the
[follow-up report](PLATFORM_DAE_RESEARCH.md). The confirmed 003 Hedges path
reaches `\\.\DAL0`; the next lower-level target is its kernel driver/service
binding, not an assumed Berlin/HD FireWire implementation.

The [kernel/settings follow-up](KERNEL_SETTINGS_RESEARCH.md) analyzes the
authenticated macOS 003 kext and bundled HAL. The supplied Windows DAL is
from 2004: its INF establishes the historical filename `dalwdm.sys`, but
not a 003-compatible implementation of the later DAE ABI.

The newer [user-space bridge investigation](USERSPACE_BRIDGE_RESEARCH.md)
supersedes that Windows-version gap: the replacement 2012 AMD64 DAL is
003-aware and matches DAE's request sizes. Its supplied PCI-only INF still
does not explain 003 installation. The MIDI component is also now analyzed;
the initially supplied AFnd was x64, not a load-compatible replacement for
x86 DHS. The replacement x86 `AFnd2` now exports all ten exact DHS imports;
see the [Console/ASIO follow-up](CONSOLE_ASIO_RESEARCH.md). The historical x64
findings remain qualified by their original file identity.
The helper/interface trace also identifies LaunchdDaemon as the actual HAL
message-port server and connects monitor enable/gains to kernel selectors
504/505 and register requests. No new mandatory proprietary transport
dependency was established.
The latest Console/ASIO study authenticates a separate `AVID003` WDM/KS
driver and its private ASIO property dispatcher. Its matching 003 INF is
available; it does not close the distinct DAL0 installation-stack gap.
The [Digi installer/legacy ASIO follow-up](DIGI_INSTALLER_ASIO_RESEARCH.md)
rules out `digicoin.dll` as that bridge: its setup actions are USB-gated.
It identifies a real delay-loaded `DirectIO.dll` dependency in legacy Digi
ASIO, with a matching x86 version originally found in the CrossOver bottle.
The [DirectIO follow-up](DIRECTIO_RESEARCH.md) now traces that byte-identical
Desktop `DirectIO32.dll`: its 003-aware Hedges path reaches DSI/DAL and
confirms clock/monitor register mappings. The macOS kext and helpers remain
the primary Mac transport reference; no additional mandatory binary was found.
The [Mac personality follow-up](MAC_PERSONALITY_RESEARCH.md) now analyzes
the supplied Mac 003 bundle/resources, matching HWC and Pro Tools launcher.
It identifies the already supplied `Pro Tools.framework` as the real host
entry target and recovers the localized display map from the complete bundle.
The [Mac host report](MAC_HOST_RESEARCH.md) now traces that exact framework's
Hedges DAE/CoreMIDI adapters and separates ordinary control, asynchronous
MIDI and host-only transport actions. Matching i386 Mac DAE/DSI/platform
framework executables are the next concrete bridge leads.

## Start with these

| Priority | File | Why it matters | Availability |
| --- | --- | --- | --- |
| 1 | `003.dll.rsr`, specifically its three extracted `CODE` images | Actual Intel HEX address/data images accompanying the 003 personality; strongest new lead into device-side implementation | Present and extracted locally; target CPUs/roles still unknown |
| Analyzed | `DigiPlatformSupport.dll` | Resolves DSI's hardware object to synchronous IOCTLs on `\\.\DAL0`; identifies `dalwdmservice` registry lead | Present and analyzed; exact hash in follow-up report |
| Analyzed | `DSI.dll` | DAE's imported streaming, buffer and DAL entry points have now been traced; concrete recovered engines are not authenticated as 003 paths | Supplied and analyzed; see the DSI report |
| Analyzed | `DAE.dll` | Authenticated 003 enum, Hedges DAL session/port lifecycle, and separate system-display packets through port 7 | Present and analyzed; exact hash in follow-up report |
| 2 | `CFnd.dll` plus `003_Resource*.dll` | Confirmed resource/localization path needed to recover the remaining LCD character mapping | Present |
| Analyzed / binding gap | Newer `Dalwdm.sys` (GUI `dalwdm2.sys`) with matching 003 INF/stack | Confirmed `8000219C`, matching DAE ABI, local queues and 1394 IRBs | 2012 SYS analyzed; supplied PCI-only INF does not bind 003 |
| Analyzed | `Avid00Console.sys` and matching INF | Authenticated 003 WDM/KS service, private ASIO properties, 1394 lower requests and notification lifetime | 2014 SYS/INF analyzed; not a proved DAL0 bridge |
| Analyzed | `Avid00_Asio.dll`, `Avid00_pAsio.dll` | Real ASIO implementations with event-based AMD64 and pending-IRP x86 buffer notifications | Both analyzed statically; no cross-bitness DLL bridge established |
| Analyzed | `digiasio.dll` (x86, 10.3.0.28) | Legacy ASIO -> DirectIO lifecycle, 003 clock-property mapping and DHS setup | Desktop original analyzed; distinct from the bottle's older AMD64 system32 copy |
| Analyzed | `DirectIO.dll` (x86, 10.3.0.28; GUI `DirectIO32.dll`) | 003-aware Hedges -> DSI/DAL sessions, clock/status registers and monitor packing; all 29 Digi ASIO delay imports match | Byte-identical Desktop original analyzed; former bottle path now absent |
| Analyzed / low 003 relevance | `digicoin.dll` | Media co-installer driver selection, explicitly gated to USB IDs | No FireWire 003 setup bridge found |
| Analyzed | `Avid00Family` (GUI name `Avid00Family2`) and bundled HAL | Authenticated macOS 003 audio/MIDI transport, register/state lifecycle and monitoring adapter | Supplied kext analyzed; older ProToolsInfo/InterLok code inventoried only |
| Analyzed | `Avid 003 Family.plugin` executable | CoreMIDI endpoint publication and mapped queue bridge to kernel selectors 500/501 | x86_64 slice analyzed; packet records and wire slots distinguished in bridge report |
| Analyzed | `LaunchdDaemon`, `DeviceInterface.dylib` | Actual HAL server, direct-monitor state/gain and selector 504/505 bridge | Thin i386 originals analyzed; byte-identical to installed copies |
| Optional | Complete Avid 003 control-panel app bundle/resources | UI and settings-persistence context | Not supplied as a complete app; standalone MIDI executable is not the control-panel app |
| 3 | `DigiTrace.dll` | Explicit runtime-loaded tracing library; may help interpret diagnostic/firmware error paths | Not in the supplied folder |
| 4 | `ProTools.exe` and possibly additional host modules | Resolve application-supplied callbacks and personality creation; not a new wire codec by themselves | Executable present |
| Analyzed / selected paths | Intel Mac Pro Tools 10.3.9 with complete plugins/resources | Mac personality, localized display mapping and concrete Hedges host callbacks | 003/HWC/launcher and selected host DAE/CoreMIDI paths analyzed; not an exhaustive review of the host framework |
| Next Mac bridge targets | Matching i386 `DAE`, `DSI`, `DigiPlatformSupport` framework executables | Host Fic imports bind to DAE; DSI and platform frameworks are declared Mac dependencies | Absent from extracted app's private framework paths when checked; other installer/application-support components not ruled out |
| Analyzed | `DHS.dll` | Real generic settings paths, but no verified DSI-peripheral/DAE-003 crosswalk | Present and analyzed; UI labels alone do not establish 003 controls |
| Analyzed / exact imports matched | `AFnd.dll` (GUI `AFnd2`) | Stem/channel-format utilities, not a new 003 control sender | Replacement x86 file matches all ten original DHS AFnd imports; application loading not tested |
| Low | `DFW.dll` | UI/application framework; imported application pointer has no direct native-program xrefs in the current analysis | Present |
| Low | `DigiExt.dll` | No direct native or HWC import found in the inspected PE tables; do not prioritize based on the name alone | Present |

`HWC.dll` has already been analyzed alongside `003.dll`; it is not a newly
missing file. Windows system libraries and the C/C++ runtime are not high-value
targets for the proprietary surface protocol.

## 1. Companion resource file: three Intel HEX images

`003.dll.rsr` is a classic resource-fork container, **not a PE DLL**.
Its map has two types: `CODE` and `TEXT`, with resource IDs 24, 25 and 26 in
each. Each `TEXT` resource is a version label paired with a same-ID `CODE`.

The `CODE` payloads are address/data images in Intel HEX text. Every line's
byte count and checksum was validated. Data ranges and source lengths are:

| ID | Paired label | HEX payload bytes | Unique addressed data bytes | Address range |
| --- | --- | --- | --- | --- |
| 24 | `v8.0.0.314` | 1,427,884 | 593,322 | `00000000..00090DA9` |
| 25 | `v8.0.0.314` | 23,234 | 8,237 | `0000A100..0000EFFF` |
| 26 | `b7.3.0.116` | 946,317 | 393,216 | `00000000..0005FFFF` |

The container layout, version labels and HEX records make these strong
**firmware-image candidates**. They do not yet prove which processor, Console/
Rack variant, boot stage or programmable device each image targets.
The runtime path that consumes these resources still needs tracing.
Do not select an instruction set or flash target based on file size or names.

Exact payload copies, with no reformatting, are available under:

```text
build/protocol-research/003-resources/
  003-CODE24.hex
  003-CODE25.hex
  003-CODE26.hex
  manifest.json
```

Import the extracted payload as Intel HEX rather than treating the whole RSR
as x86 code. Identify/confirm the target architecture before automatic analysis.
The original resource file is unchanged.

**CODE25 caveat:** it has two type-01 EOF records. The first has address `BE74`,
the second `0000`; both checksums are valid. No non-EOF records follow the first.
This was preserved exactly. Do not silently normalize it or assume that the
first address is an entry point without understanding the original loader.

Payload SHA-256 identities:

| File | SHA-256 |
| --- | --- |
| `003-CODE24.hex` | `59c7b31d263bf949a57eb0cb99be78069b32f0ce466b26db0f63239dec3f3978` |
| `003-CODE25.hex` | `8c3e2ca221dd079d15abc53a2d8ad983e0b56b25b460f0e7064bb6229588b63c` |
| `003-CODE26.hex` | `04864db6e9c285bfd5582b919d9f16fbe14e4f4f2f042675fa1d495178932c7b` |

These local binary-derived payloads are not copied into production source or
redistributed. The manifest retains the original container hash and exact
payload identities.

## 2. Hardware-engine chain: HWC -> DAE -> DSI

The direct PE imports of `003.dll` are:

```text
ADVAPI32.dll, CFnd.dll, DFW.dll, DigiPlatformSupport.dll, HWC.dll,
KERNEL32.dll, MSVCP80.dll, MSVCR80.dll, USER32.dll
```

`DAE.dll` is **not a direct native-module import**. It is an HWC dependency.
The nine HWC-to-DAE imports at `HWC.dll:650BB670..650BB690` concern plugin
control value/type/default/step/orientation/name/string conversion.
This explains host plugin integration, not a hidden native surface transport.

DAE then directly imports DSI. Particularly useful DAE IAT entries:

| DAE virtual address | DSI import |
| --- | --- |
| `DAE.dll:6243CF2C` | `_DsiIsocPrime@28` |
| `DAE.dll:6243CF30` | `_DsiIsocStart@8` |
| `DAE.dll:6243CFAC` | `_DsiFlushHardwareBuffers@0` |
| `DAE.dll:6243D03C` | `_DsiCallDal@20` |
| `DAE.dll:6243D0A4` | `DsiIsochEngine_GetNumberOfIsochEngines` |
| `DAE.dll:6243D0A8` | `DsiIsochEngine_GetIsochEngines` |
| `DAE.dll:6243D160` | `DsiIsochEngine_StartStreaming` |
| `DAE.dll:6243D164` | `DsiIsochEngine_StopStreaming` |

These are **import-pointer addresses**, not addresses of the DSI implementations.
They give concrete xref starting points when DAE/DSI are loaded.
DAE also references DSP, FPGA serial and TDM operations for other devices.
Do not assume every DSI function applies to the 003.

DSI is now available and analyzed. Its `_DsiCallDal@20` implementation at
`DSI.dll:100150B0` delegates to `DigiPlatformSupport.dll`'s hardware object,
imported at `DSI.dll:100AF044`; device enumeration also crosses that boundary.
The modern streaming exports at `DSI.dll:1009A2F0/1009A3B0` dispatch to engine
interfaces. The concrete Berlin engine is associated with a different card
family, while the older prime/start/flush exports can resolve to no-op
compatibility methods. These findings make platform support and the actual
003 device binding more valuable than assuming the exported names identify
the FireWire implementation.

DSI firmware checking is guarded by vendor/device descriptors and
D200/D300/D400/D700 family selection. The inspected file-transfer path is
card-window based, not an established loader for `003.dll.rsr`. Exact
addresses, version/integrity checks and limits are in the DSI report.

The supplied `ProTools.digitrace` enables a `DTF_DSI_FIRMWARE` diagnostic
facility for firmware-update errors, plus DAE host-device/engine error logging.
This independently supports investigating DSI's firmware paths, but it does
not identify a firmware write protocol or authorize running an updater.

Other DAE dependencies missing here include `AFnd.dll`, `DSK.dll`,
`DSPManager.dll`, `TIDspMgr.dll`, `TISys.dll`, `AAXHost.dll` and `AAXShared.dll`.
Do not request all of them blindly: follow DSI and the actual device-specific
call chain first.

## 3. LCD/localization chain: CFnd and resource DLLs

The native controller builds a character map at `003.dll:65012C90`. A resource
string call for ID `0x118` is visible at the beginning; later entries populate
the high-bit character mapping used by the LCD text sender.

The localized resource loader at `003.dll:65038790` derives a resource-library
base by appending `_Resource` to the native module basename. It calls
`CFnd.dll`'s `I18N_Utils::GetResourceDLL` through
`003.dll:6508395C`. If no resource library is returned, it retains the native
module handle. String loading at `003.dll:65036F50` uses `LoadStringW`
through `003.dll:6508414C`.

The supplied `003_Resource404/407/40C/411/412/804/C0A.dll` files match that
family. The inspected `003_Resource411.dll` has no import/export functions,
consistent with a resource-only image; its resource tables, not disassembly,
are the next useful surface.

The confirmed distinction is:

- `003_Resource*.dll`: resource/localization loader path and LCD glyph mapping.
- `003.dll.rsr`: separate classic resource container with HEX `CODE` images.

They must not be conflated. There is no evidence that loading localized strings
itself uploads the HEX images.

## 4. Dynamically loaded library: DigiTrace, not a secret surface codec

Ghidra xrefs establish this exact path in `003.dll`:

1. `65036930` selects `DigiTrace.dll`.
2. `65036840` resolves named procedures via `GetProcAddress` at IAT `65083F60`.
3. `65036560` uses the loader at `65036450`, whose `LoadLibraryW` IAT is
   `65083F68`.
4. The resolved names concern trace activation/configuration, formatted output,
   memory/stack logging, facility priorities, handlers, timestamps and log paths.

Thus the dynamically loaded file is a real new dependency lead, but the observed
symbols identify diagnostics rather than additional ring/meter/LCD commands.
It is lower priority than firmware candidates and DSI.

A `Kessel.dll` string also exists in native version data at
`003.dll:6508A8C0`; it has no xrefs in the current analysis. The class names use
Kessel, but this alone does **not** prove a missing runtime `Kessel.dll`.

## 5. Host callback boundary

The factory export `003.dll:65003585` accepts object kind `0x12` for personality
information and `0x76` for the controller. Its information path includes
version `10.3.0` and the `003 Control Surface` label.

Initialization at `003.dll:65009C00` receives host task, personality, app-data
and callback inputs and forwards them to the HWC framework. Output serialization
at `HWC.dll:650040BB` passes a MIDI metadata packet to a function pointer stored
on the I/O manager. That call target is supplied at runtime.

Consequently, a static direct-import list cannot identify the actual downstream
MIDI destination/ownership implementation. The next host-module analysis should
find the personality factory's caller and callback installation, not assume the
callback is implemented in DFW merely because DFW is imported.

`DigiPlatformSupport.dll` provides `gPSThread` through the native IAT
`003.dll:650839E0`, referenced in the controller constructor
`003.dll:6500FAE0`. This is a concrete thread-management link, not proof of
a device heartbeat. The `DFW.dll` `gApplication` import at native IAT
`650839B0` has no direct xrefs in this program's current analysis.

## 6. Avoid these false leads

- `DigiNet.sys` is identified by its INF as Ethernet/NDIS support, not the
  003 FireWire driver.
- `ProToolsNative_FW_d400/d410/d411.bin` filenames alone do not establish
  Digi 003 applicability. The newly parsed companion CODE images have stronger
  provenance, although their exact hardware roles also remain unproven.
- No observed static import of `DigiExt.dll` means it should not outrank a
  confirmed call/import chain solely because it sounds hardware-related.
- DAE's DSP/TDM/AAX dependencies cover many Pro Tools devices and plugins.
  Keep the trace tied to a confirmed 003 device path.

All addresses refer to the exact owner-provided release used by the
[native protocol reference](NATIVE_PROTOCOL.md). Native and HWC module hashes
are recorded there; the session evidence also retains PE import/export metadata
for the additional supplied modules.
