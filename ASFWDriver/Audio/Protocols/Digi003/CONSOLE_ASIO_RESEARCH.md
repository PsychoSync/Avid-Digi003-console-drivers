# Digi 003: Windows Console/ASIO and matching x86 AFnd

Read-only interoperability research of the newly supplied binaries. This
continues the [user-space bridge study](USERSPACE_BRIDGE_RESEARCH.md).
Independent Ghidra projects preserve the GUI's existing programs and the
earlier x64 AFnd analysis. Nothing was installed, executed on the hardware,
activated or flashed. Findings below describe selected traced paths, not a
claim that every function or firmware feature is understood.

PE addresses are preferred virtual addresses, qualified by module. Property
IDs and sizes are hexadecimal unless explicitly stated. Windows kernel APIs
and ASIO host callbacks are not Digi wire-protocol commands.

## 1. Input identities and architecture

| Input | Architecture | SHA-256 |
| --- | --- | --- |
| Replacement `AFnd.dll` (GUI `AFnd2`) | x86 PE32 | `b98000e4a55e1d9e37e7ac86abac112f87b91375750c675abbb4fa235a8c12ea` |
| `Avid00Console.sys` | AMD64 PE32+ | `58d56d92eb1327c8b3e250003800945f8902467177d12b512d9cb44df841609c` |
| `Avid00_Asio.dll` | AMD64 PE32+ | `247869bec3801aa5c6ac4c1c07394f6f7df4c4e400f9e13e056d643b2b20bf02` |
| `Avid00_pAsio.dll` | x86 PE32 | `fa25487b0d37334d6599b00bec78b9186c45eb18825f86c2611567875c603498` |

The x86 AFnd has fixed-file version `10.3.0.28`, 102 imports and 115 exports.
Both ASIO components contain version `1.0.0.10`; the protected x86 file also
contains another fixed-version structure, `5.9.7.3492`. Do not treat a scan of
all embedded version structures as a single top-level product version.
The filename/date of a package is not sufficient to infer an internal ABI.

The small AMD64 DLL is a real ASIO implementation, **not merely a launcher
for the large x86 DLL**. The latter also contains ASIO implementation code.
Both expose COM DLL entry points and use the same private KS property-set
GUID. No cross-bitness IPC bridge or direct DLL-to-DLL loading relationship
was established. Each ASIO DLL needs a host of its own architecture; the
kernel can expose architecture-aware requests independently.

The x86 file has an InterLok/PACE program-loader entry at `pASIO:1026C36A`.
Its static audio code is visible, but many API references are indirect
loader-managed slots. The loader was not executed, removed or bypassed.
Raw imports therefore must not be mistaken for a complete inventory of
the protected audio implementation's runtime dependencies.

## 2. ASIO-to-kernel boundary

### Discovery and device authentication

`ASIO64:1800076D0` enumerates `KSCATEGORY_AUDIO`
(`dda54a40-1e4c-11d1-a050-405705c10000`) with SetupAPI. It filters device
paths for the reference suffix
`{456dc899-44b5-4220-9c43-87697c5a097c}`, opens candidates and validates their
reported driver names through `ASIO64:180006C10`.
The x86 counterpart `pASIO:100048B0` checks the reported 003, 003Rack,
002 and 002Rack ASIO names. These are code-used device checks, not just
unreferenced product strings.

`ASIO64:180006ED0` then opens separate handles to discovered interfaces,
queries/configures sample rate, reads hardware details and builds channel
maps. Its arrays allow up to four interfaces; that does **not** establish
tested aggregate-device synchronization.

The private interface uses `DeviceIoControl(002F0003)`, the standard
`IOCTL_KS_PROPERTY`, with property-set GUID:

```text
f03623e2-5eb8-4780-9728-4e05fea09e6b
```

The GUID is byte-verified at `ASIO64:180002788` and `pASIO:10001358`.
The usual request is a `20`-byte header containing GUID, ID at `+10`
and flags at `+14`: GET `1`, SET `2`. Some settings use just the `18`-byte
`KSPROPERTY` prefix; channel-name queries carry a larger request.
This is **not** the earlier `DAL0` `800020xx` session/port ABI.

### Traced properties

| ID | Operation observed | ASIO evidence |
| --- | --- | --- |
| `01`, `02` | Register per-channel double-buffer pointers | `ASIO64:180005430` |
| `03` | Register buffer-switch event handles | `ASIO64:180003EC0` |
| `04` | Release event-handle registration | `ASIO64:180004110` |
| `07` | Hand off/acknowledge buffer half; inspect status on failure | `ASIO64:180006780`, `pASIO:10004570` |
| `08`, `09` | Start, stop streaming | `ASIO64:180003EC0`, `180004110` |
| `0A` | Hardware details, including input/output counts (`114` bytes) | `ASIO64:180004300` |
| `0F` | Input/output latency pair (`8` bytes) | `ASIO64:1800044A0` |
| `10` | Buffer-size constraints (`10` bytes) | `ASIO64:1800045C0` |
| `12` | Driver/product name | `ASIO64:180006C10`, `pASIO:10003440` |
| `14` | Standard ASIO input-monitor request after channel/gain/pan conversion | `ASIO64:180005E50` |
| `16` | Streaming-error bitmask | `ASIO64:180006780` |
| `18` | Blocking x86 buffer notification, `18`-byte result | `pASIO:10006D10` |
| `19` | Cancel pending x86 notification requests | `pASIO:100035E0` |
| `1A` | Buffer frames, SET then GET/readback during buffer creation | `ASIO64:180005430` |
| `1B` | Register device-removal event | `ASIO64:180006450` |
| `21` | Sample rate | `ASIO64:180004A80`, `180006ED0` |
| `43` | Host dynamic property `dgdi`, values 0/1 | `ASIO64:180007D90`, `180007E40` |
| `44` | Clock-source configuration | `ASIO64:180004EA0` |
| `45` | Low-latency monitor enable, values 0/1 | `ASIO64:180007EE0` |
| `46` | Low-latency monitor per-channel coefficients | `ASIO64:180007F90`, `pASIO:10006E10` |

These are selected caller-side properties, not a complete kernel property
enumeration. Direction and physical effect must be checked against the
kernel handler before implementing a replacement ABI.

### Buffer creation and differing notification mechanisms

`ASIO64:180005430` sets each active device's buffer frame count and reads it
back, rejecting disagreement. It allocates `frames * 8` bytes per requested
channel: two halves of `frames * 4` bytes. Each half is separately returned
to the ASIO host. The two kernel registration records are `208` bytes each:
64 pointer slots followed by the byte count per half and alignment space.
This proves the host buffer organization, not FireWire packet geometry or
the final wire sample transform.

The supplied implementations have materially different wakeup paths:

- **AMD64:** `ASIO64:180003EC0` creates two events, registers them through
  property `03`, creates a high-priority thread and sends start `08`.
  `1800079A0` waits on both events indefinitely, determines the buffer half,
  then calls `180006AA0` to invoke the host's buffer-switch/time-info callback
  and hand the completed half back to the kernel.
  Stop `180004110` sends `09`, releases registration with `04`, signals the
  events, waits up to **1,000 ms** for the thread and closes its event handles.
- **x86 protected component:** `pASIO:10006D10` loops on a synchronous
  property `18` request returning a `18`-byte notification record.
  Stop `100035E0` sends `09`, then `19` to cancel pending requests and waits
  up to **1,000 ms** for the worker. Its diagnostic text says `INFINITE`,
  but the actual call argument is 1,000.

Do not copy the AMD64 event ABI onto the x86 implementation, or interpret a
blocking notification request as an isochronous wire transfer.

### Errors, removal and reconfiguration

After a failed half-buffer handoff, `ASIO64:180006780` queries property `16`
and increments a local failure counter. Its bit-to-host-message translation
is corroborated by the named diagnostic strings in `pASIO:10004570`:

| Mask | Meaning | Host message |
| --- | --- | --- |
| `01` | Transmit underflow | `C9` |
| `02` | Receive overflow | `CC` |
| `04` | Transmit packet failure | `CD` |
| `08` | Receive packet failure | `CE` |
| `10` | Reset request | `03` |
| `20` | Transmit overflow | `CA` |
| `40` | Receive underflow | `CB` |
| `100` | Rate mismatch | `D0` |
| `200` | Invalid clock | `D1` |

Extended notifications depend on host opt-in/state; they are not guaranteed
for every ASIO client. Remaining status can produce general-streaming-error
message `C8`. These masks are useful diagnostic categories, but do not prove
which low-level fault caused this project's zero-DBC receive failures.

`ASIO64:180006450` registers a separate removal event through property `1B`.
The worker at `180006660` requests a host reset and, when opted in, reports
device removal (`CF`); it stops active streaming and closes the driver path.
This is not proof of automatic recovery after every FireWire bus reset.

Rate changes at `180004A80` stop the kernel stream, set property `21` on
active interfaces and restart when the object was running, then notify the
host. Clock selection at `180004EA0` likewise stops/restarts around property
`44`. These lifecycle transitions must not be reduced to live register writes.

### Monitoring and host extensions

`pASIO:10006E10` explicitly labels property `46` as
`GoodmanAsioLLMUpdateChannel`; it maps the logical channel first and passes a
`0C`-byte record containing channel `u32`, left coefficient `u16` at `+4`,
and right coefficient `u16` at `+8`, with intervening/trailing padding.
The AMD64 counterpart uses the same layout. Property `45` enables monitoring.
These 16-bit caller coefficients must not be substituted directly for the
macOS helper's previously recovered packed register-gain words.

There is also a separate standard ASIO `kAsioSetInputMonitor` path:
`ASIO64:180005E50` remaps the requested channels, converts gain/pan to fixed
point and sends a five-word (`14`-byte) payload using property `14`.
That API is not interchangeable with the private `45`/`46` monitor pair.

`ASIO64:180005E50` implements Pro Tools `future()` extensions as well as
ordinary ASIO requests. This includes optional error reporting, two-state
`dgdi` configuration and `dgfs` footswitch persistence under the ASIO settings
registry path. Separate saved `DeviceControlMode` state must not be equated
with `dgdi` solely because both are integer settings.
The presence of those host extensions does not make AFnd or DAL a dependency
of this ASIO transport.

Both ASIO implementations include a control-panel entry. The AMD64 version
opens its own dialog resources (`180008850`); x86 sets up local dialog state
at `100063E0`. The `p` prefix is not sufficient evidence of a panel-only DLL.

## 3. AFnd2: the original DHS dependency gap is closed

The replacement x86 AFnd exports **all ten exact decorated symbols** imported
by the previously supplied x86 DHS. They comprise the stem-format iterator,
comparisons/dereference/increment/decrement and format name/channel/pair-width
helpers. Architecture and exact symbol names now match; this is not a claim
that an original Windows application was successfully loaded or tested.

Relevant exported entry points:

- `AFnd32:10001514 GetFormatWidth` indexes the channel-width table.
- `100012EE GetFormatPairWidth` indexes the independent pair-width table.
- `10001500 GetFormatName` selects localized resource strings.
- `100016D1` initializes context-specific iteration over 13 or 15 entries.
- `10001762` increments the ordinal and marks exhaustion with `FFFFFFFF`.
- `1000150A` validates then dereferences the iterator's current format.

Several exports are jump stubs; the decompilation follows their destinations.
The selected semantics are format/channel-layout infrastructure, consistent
with the earlier x64 study. No new native console sender or basis for changing
audio scaling was established. Exact symbol compatibility does not resolve the
separate DHS-to-003 peripheral/property crosswalk.

## 4. Console SYS: the ASIO endpoint is authenticated

The supplied `Avid00Console.sys` is version `9.0.8.3600`, 516,896 bytes,
preferred base `10000`. Its matching INF installs demand-start kernel service
`AVID003`, binds `1394\DIGIDESIGN&_003` and listed 002 variants, and registers
wave/MIDI/mixer KS interfaces. This is a concrete 003 installation binding,
but **not** the missing installation explanation for the separate 2012 DAL.

`ConsoleSYS:23868` contains the explicit 003 hardware-ID branch.
Initialization at `11EE4` and filter-factory setup at `14A4C` establish a
WDM/KS filter driver. Its import table contains 98 Windows kernel/KS/HAL
imports and no proprietary transport DLL.

### Exact ASIO/property-table connection

The GUID at `ConsoleSYS:28380` is the exact ASIO private property GUID
recovered above. Descriptor `2BCF8` points to the property array at `2A900`,
declaring `47` items (71 decimal), with `48`-byte entries.
This directly connects the ASIO callers to this SYS without assuming a
DAL-to-Console bridge.

Selected kernel-side correlations:

| Property | Handler(s) | Authenticated behavior |
| --- | --- | --- |
| `01`, `02` | `1793C`, `17A38` | Separate buffer-registration callbacks; normalize pointer arrays for 32-bit callers |
| `03` | `17B34` -> `12A34` | Reference nonzero event objects across four handle slots; includes WOW64 widening |
| `04` | `17BFC` -> `12BC4` | Release the event-object references |
| `08`, `09` | `1800C`, `18068` | Dispatch stream start/stop through `13170`, `1336C` |
| `16` | `1811C` | Return **and clear** pending error/status bits |
| `18` | `17ED0` | Queue a cancelable KS IRP and return `STATUS_PENDING` |
| `19` | `17F6C` | Remove and complete pending notification IRPs |
| `1A` | `1768C`, `176E4` | Get/set device buffer size |
| `1B` | `17C4C` | Separate notification-registration path |
| `43` | `17254`, `172E8` | Get/set callbacks exist; physical meaning not independently resolved |

Table minimum sizes are not complete payload specifications. For example,
the buffer properties declare a `104`-byte minimum, while the verified AMD64
ASIO caller sends `208` bytes. Event registration retains four slots, while
the supplied AMD64 ASIO thread waits on two nonzero events.
The pending-IRP path independently confirms that x86 property `18`/`19` is
an alternative notification mechanism, not guessed event behavior.

### Lower transport, registers and recovery

`ConsoleSYS:1CA34` constructs internal-device-control requests using
`IOCTL_1394_CLASS` (`0022021D`) and calls the lower driver. The asynchronous
isochronous request builder `1D73C` uses the same lower IOCTL, with
completion/requeue handling at `1DAA4`. The exact installed lower device
stack still needs installation/runtime evidence; this does not prove DAL
delegation.

Register transfers route through `1D390`; wrappers `2268C`/`22760` byte-swap
values around that path. The 003 initialization branch writes rate/clock-area
addresses `E0000110` and `E0000118` through `22850`.
Recovery helper `1E008` reads `E0000110`/`E0000114`, compares cached state and
can clear/rewrite format-related configuration on disagreement.
This authenticates limited register-state recovery, **not** a complete
bus-reset/reconnect/sleep state machine or every clock-selector meaning.

Audio builders `2015C`/`20270` use frame/stream geometry, four-byte channel
slots and an eight-byte prefix before submitting isochronous requests.
The prefix alone is insufficient to authenticate CIP/DBC/SYT semantics,
packet cadence or sample-byte transform equivalence with the macOS driver.
Those remain explicit follow-up traces, not implementation-ready findings.

The inventory also names separate 003 MIDI interfaces and
`AsyncMidiControl`/`MidiControl` objects. Their wire grammar and any mapping
to macOS control stream 7 were not established in this pass.

## 5. Evidence, remaining inputs and limits

The independent projects are `ASIO2014`, `PASIO2014` and `AFnd32Protocol`.
All discovered nonexternal/nonthunk bodies exported by the analysis script
decompiled: 122, 209 and 832 respectively. These counts are analysis coverage,
not proof that protected/indirect paths or every possible function were found.

`verify-asio-afnd32.py` checks the retained original identities, both property
GUIDs, all ten DHS import names and every exported instruction's original-file
bytes. It verified **6,276**, **10,747** and **23,178** unique instruction
addresses respectively. Private evidence, inventories and generated
decompilations stay in the session directory, not production code.

The separate `ConsoleKernel2014` project inventories 389 functions, 3,248
symbols and 257 defined strings. Targeted SYS analysis covers 69 functions.
The reusable PE verifier checked **11,248 instruction records and 33 byte
claims**, including property descriptors/GUID and transport/register
instructions, with zero mismatches. Coverage is selective, not exhaustive.

The `003.xml` supplied alongside these files is a UI view hierarchy containing
dynamic-property bindings. It is not a firmware image or wire-command schema.
Its optical-format radio group `optf` binds `dgdi` to values 0/1; its footswitch
group binds `dgfs` to 1/0. These four-character IDs match the ASIO `future()`
dispatcher. This supplies a concrete UI-to-ASIO connection, but does not by
itself establish all physical clock/optical-mode semantics or the separate
DHS-to-DSI device crosswalk.
The x86 ASIO debug path names an internal `madiofw.pdb`/`madiofw.dll` build;
an internal image name is not evidence of another required runtime DLL.
An exact matching PDB would improve naming/type recovery if legitimately
available. InterLok libraries are not a priority for recovering the 003 protocol.

Useful next inputs, ranked by the gap they close:

1. **The matching 003-aware DAL installation INF/service/filter-stack metadata.**
   The newly supplied Console INF explains `AVID003`, not how the other
   `DAL0` backend is installed or whether the two coexist.
2. **Exact matching PDBs**, if available, for Console/ASIO. These would resolve
   indirect callback types and naming; an unrelated-version PDB should not
   be applied by force.
3. **Device-side firmware CPU/role identification and coordinated captures**
   for packet/reset/clock behavior. The already extracted firmware candidates
   are stronger leads than guessing additional host DLLs by filename.
4. **The complete macOS control-panel app bundle**, for remaining UI/preset
   persistence context. Its transport helper has already been analyzed.

No newly missing proprietary transport DLL was established. The matching x86
AFnd dependency is no longer missing. Additional code already present in these
binaries can still be traced without requesting more inputs.

### Follow-up: newly located INF copies

The Desktop and CrossOver Digi003 bottle copies of `Dalwdm.inf` are
byte-identical, SHA-256
`09d7c17b7f5de7d9d531b1549e9f2d3ed27f412134f67e602d3ba92fb9dd708c`.
They declare AMD64 version `10.3.0.28` and install `dalwdmservice` using
`%12%\dalwdm.sys`. Every listed device-model binding is PCI; neither file
binds the 003 FireWire hardware ID or declares an UpperFilters/LowerFilters
connection to AVID003. Their presence in a compatibility bottle is not
evidence of a functioning Windows kernel-driver stack.

The newly supplied `Avid00Console64.inf` is byte-identical to the previously
analyzed `Avid00Console.inf`, SHA-256
`eaa5600328272961555481f8748dbd7c27456984bcb4cb02bcecedc1d0c3b2be`.
It confirms the already established 003 -> AVID003 -> Console SYS binding,
but adds no DAL relationship.

The DAL INF also registers a media-class co-installer entry naming
`digicoin.dll,MboxCoInstaller`. This is a concrete installer-code lead,
not proof that the co-installer connects DAL to the 003. A same-package
`digicoin.dll` or original installer could clarify that setup behavior.
No additional 003-specific INF filename has been established.

**Co-installer follow-up:** the
[Digi installer/legacy ASIO study](DIGI_INSTALLER_ASIO_RESEARCH.md) now
traces `digicoin.dll`. Its installation actions are gated to three USB IDs,
not the 003 FireWire ID, so this is not the missing DAL/AVID003 bridge.
The separately supplied `digiasio.dll` exposes a concrete x86 DirectIO
dependency, with an exact-symbol-compatible copy already located locally.

No driver implementation, installed build 46 or staged candidate 47 was changed.
No audio-cut/distortion root cause or complete firmware model is claimed.
