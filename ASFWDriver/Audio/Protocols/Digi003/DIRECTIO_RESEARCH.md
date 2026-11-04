# Digi 003: legacy DirectIO backend

Read-only interoperability analysis of the supplied x86 `DirectIO32.dll`.
This extends the [legacy Digi ASIO investigation](DIGI_INSTALLER_ASIO_RESEARCH.md)
through its actual backend, rather than treating an export-name match as an
implementation trace. No proprietary code was executed, no device commands
were sent and no driver was installed or changed.

## 1. Input identity and scope

| Property | Value |
| --- | --- |
| Current original | Desktop `untitled folder/DirectIO32.dll` |
| Architecture | x86 PE32 |
| File version | `10.3.0.28` |
| Size | 2,314,360 bytes |
| Image base | `10000000` |
| SHA-256 | `113fb9452a2763d0eb00b7167b8f332182c39e3e9379a9f7f229510372075074` |
| Ghidra research project | `DirectIO32Research` |

This is byte-identical to the earlier x86 `DirectIO.dll` found under the
CrossOver bottle's `Program Files (x86)/Avid/Pro Tools`. That old path is
no longer present. The Desktop name is a relocation/rename, not evidence
of a different build. It exports all **29 exact DirectIO delay imports**
requested by the analyzed x86 Digi ASIO. The separate AMD64 `DirectIO.dll`
must not be substituted into this x86 chain.

The inventory contains 12,188 functions. Analysis was selective: exported
device/settings entry points, manager dispatch, the Hedges Windows class,
DAL marshaling, callbacks, MIDI and monitor/register helpers. It was not
a semantic review of every function or other supported interface.

## 2. Actual 003-aware path

The exported wrappers lock the global driver manager, resolve a device,
dispatch through its vtable and translate return codes. Examples:

| Operation | Export wrapper | Manager | Hedges Windows method |
| --- | --- | --- | --- |
| Get device type | `1000392C` | `10023620` | `1005AFA0` |
| Set peripheral value | `10001C21` | `10021A70` | `10059430` |
| Set monitor gain | `100050CE` | `10025080` | `10058C90` |

Constructor `1005A390` installs `CHedgesDeviceWindows::vftable` at
`101779C4`. Its type method at vtable offset `F8` directly calls
`_DsiCallDal@20(8000219C, 0, 0, &result, 4)`. In the normal Hedges mode,
result 1 selects type `14`; the other branch selects type **`17`**, the
003 type already authenticated in Digi ASIO and DAE. The separate mode
flag selects type `15` (FWx). This is actual Hedges/003-qualified code,
not an inference from a generic FireWire string.

DirectIO imports `_DsiCallDal@20`, `_DsiGetDalHandle@4` and
`_DsiGetIDalBalanceForCard@8`. Together with the earlier
[DSI/platform trace](PLATFORM_DAE_RESEARCH.md), this confirms:

```text
legacy Digi ASIO -> DirectIO Hedges -> DSI/DAL -> Windows kernel backend
```

It does not prove how a particular Windows installation binds a FireWire
003 to DAL0, or make the separate Console WDM/KS property interface the
same ABI. The supplied DAL INF remains PCI-only.

## 3. Session and notification boundary

`1005B010` builds the Hedges acquisition request, including requested
frames and input/output buffer address arrays. The x86 pointers occupy
64-bit sign-extended address slots. Its typed marshaler `1005CFF0` uses
`1005D140`, which returns **`150` hex**, for request and response sizes.
The returned session identifier is stored as two 32-bit words at object
offsets `2E0/2E4`; subsequent register operations use that session.

These IOCTL numbers come from startup initializers, not guessed values
for zero-filled global storage:

| Operation | Initialized global | Initializer | Code |
| --- | --- | --- | --- |
| Acquire session | `101C6124` | `1016B360` | `800020A8` |
| Release session | `101C61C4` | `1016B380` | `800020AC` |
| Start session | `101C6128` | `1016B3C0` | `800020B4` |
| Write register | `101C61A8` | `1016B4A0` | `800020D0` |
| Read register | `101C61B4` | `1016B4C0` | `800020D4` |

`1005A910` obtains a DAL handle and waits using direct `DeviceIoControl`
code **`800020B0`**, with `20`-hex-byte input/output records beginning
with the session identifier. It dispatches buffer notifications, errors,
exit and callback events; it closes the handle when the loop ends.
For example, event 2 exits, event 3 services buffer state under a critical
section, and event `B` invokes the registered callback. These are host
notification records, not 003 FireWire packets.

The MIDI receive loop at `1005BF50` uses **`800020C4`**, a `18`-hex-byte
request/response and an `80`-hex-byte requested count, draining until
the returned count is zero. Submission at `1005C0B0` uses **`800020C0`**
and a `18`-hex-byte request. This corroborates the previously recovered
DAL MIDI/port lifecycle; it does not supply a new console command format.

## 4. Logical clock settings now reach real registers

Hedges `SetPeripheral` at `10059430` caches the logical value and calls
the relevant register helper. Register writes reach virtual offset
`308`, method `1005C2F0`; reads use offset `30C`, method `1005C360`.
They marshal session, address, a `FFFF` field and the value through DSI,
using the initialized `800020D0/D4` codes above. A zero session returns
`E840`; these are not free-standing raw register writes without acquisition.

| Logical property | Hedges helper | Register/value |
| --- | --- | --- |
| `2`, clock source | `100593D0` | `E0000118`: logical `3 -> 1`, `4 -> 2`, `C -> 3`; other values map to 0 |
| `3`, optical mode | `10059230` | `E000011C`: cached logical value |
| `16`, S/PDIF compatibility cross-check | `10059260` | `E0000120`: zero becomes 0; nonzero becomes 3 |

Thus the ASIO-facing clock values are **not raw register values**:
logical Word Clock `C` becomes raw 3; SPDIF 3 becomes raw 1; ADAT 4
becomes raw 2. This agrees with the independently recovered
[Mac register model](KERNEL_SETTINGS_RESEARCH.md).
The S/PDIF compatibility label comes from that Mac cross-check, not a
new DirectIO symbol. Property `16` is not the monitor-enable register.

Property `2F` reads actual external-clock state through `10059290`:

| Register | Handling in this method |
| --- | --- |
| `E0000114` | Converts codes 0/1/2/3 to 44100/48000/88200/96000 Hz; unknown code becomes 0 |
| `E0000134` | Copies the read value to the second output word |
| `E0000118` | Copies the read value to the third output word |
| `E0000130` | Copies the read value to the fourth output word |

Those last three word meanings are not newly inferred here. Failed reads
make the method's success byte false. Cached clock/optical getters alone
do not establish hardware lock.

While running, a successful property update can reach `100548C0`, which
invokes the host callback at virtual offset `2D4` with `FFFFE871`. This is
a host reset/reconfiguration notification, not proof of an in-place
glitch-free hardware change.

## 5. Monitor coefficient and channel mapping

`10058C90` requires acquisition and rejects a positive ramp argument.
It remaps the logical input, converts a double to an integer after two
multiplications, shifts left eight bits, caches the result and only sends
a register write if the cached word changed. The assembly, rather than
the incomplete floating-point decompilation, establishes:

```text
coefficient = integer_convert(linear_gain * 0.25 * 8388608) << 8
address = E0000200 + (bank != 0 ? 100 : 0)
          + hardware_channel * 8 + output * 4
```

All addresses and offsets in that expression are hexadecimal. Double
constants at `10174B28` and `10177840` are exactly 0.25 and 8388608.
Unity gain therefore produces **`20000000`**.
The `NEG/SBB/AND 100` sequence at `10058D79` selects bank 1's extra
`100`; bank 0 is **`E0000200`**, bank 1 **`E0000300`**. Do not reverse
the banks based on a misleading high-level expression.

This is the same coefficient/register arrangement as the
[Mac monitor helper](USERSPACE_BRIDGE_RESEARCH.md), but DirectIO takes
linear gain here. It does **not** perform the Mac helper's dB-to-amplitude
conversion, mute threshold or amplitude cap in this particular method.
Do not reuse it as an analog preamp or audio sample-scaling rule.

`10059870` maps the one-based logical channel using the active layout:
when the layout is 18 channels, logical inputs 1..8 map to hardware 0..7,
9..16 to 10..17, and 17..18 to 8..9. In the 10-channel layout it uses
input minus one. `100597A0` selects the 10-channel layout if optical mode
is nonzero or sample rate exceeds 48000, otherwise 18. These are host
buffer/monitor indices, not MIDI channel numbering.

## 6. What this means for the Mac replacement

The macOS driver stack already contains the core FireWire and 003 bridge:

- `Avid00Family`: register access, isochronous audio and kernel MIDI.
- Bundled HAL and `LaunchdDaemon`/`DeviceInterface.dylib`: host state,
  settings and monitor-gain translation.
- CoreMIDI plugin: endpoint publication and queues into the kernel.

Those paths are already recorded in the
[kernel report](KERNEL_SETTINGS_RESEARCH.md) and
[user-space bridge report](USERSPACE_BRIDGE_RESEARCH.md). They remain the
primary references for a macOS implementation. Windows DirectIO provides
independent confirmation of logical settings and lifecycle; it is not
another mandatory component to recreate or install on macOS.

An owner-supplied **Intel Mac Pro Tools release that supported the 003**
could still help with host initialization order, control-surface/display
ownership, callbacks, preferences and the Mac personality/resource pair.
Preserve the complete application bundle and accompanying 003-related
plugins/resources; isolated executables can omit the useful data.
Match each dependency's architecture to its importing host module.
An unrelated current Apple Silicon release is not the preferred substitute.
Pro Tools is useful supplementary evidence, **not a prerequisite for the
already recovered low-level bridge**.

No new mandatory missing binary was established by this trace. Strings
such as `digifw.sys` or `dgfwdio.dll` in this multi-device library do not
prove that the 003-qualified Hedges path loads them. The unresolved
Windows installation binding should not block Mac driver work.

## 7. Verification and limits

Private session script `verify-directio32.py` verified the exact original
hash/version, all **3,367 unique instruction addresses** in 79 selected
function exports (**11,643 instruction bytes**), six Hedges vtable slots,
startup IOCTL constants, clock/status register constants and all 29 ASIO
delay-import names. No instruction-byte mismatches were found.
Monitor constants and key floating-point/bank instructions were also
checked against the original PE. Research used an isolated headless
project and left the GUI analysis intact.

This does not claim complete protocol recovery, explain bus-reset/firmware
behavior, prove the installed DAL/Console relationship, or diagnose the
zero-DBC audio cutouts. No production code or build 46/47 binary changed.
