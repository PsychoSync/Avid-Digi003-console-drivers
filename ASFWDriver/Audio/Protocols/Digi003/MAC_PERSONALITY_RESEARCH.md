# Digi 003: Mac personality, display resources and host entry point

Read-only analysis of the owner-supplied Pro Tools 10.3.9 Mac files.
This follows the [native surface reference](NATIVE_PROTOCOL.md) and
[DirectIO research](DIRECTIO_RESEARCH.md); it is not a new driver build.
No application, installer script, firmware updater or hardware command was run.

No Ghidra MCP endpoint was exposed in this session. Separate headless Ghidra
projects were used against the original local files, without altering the
user's GUI project. All addresses below are **module-relative virtual
addresses in the named Mach-O**, not Windows DLL addresses or file offsets.

## 1. Original identities and coverage

Inputs are in Desktop `Pro Tools Research Files`.

| Module | Architecture / size | SHA-256 |
| --- | --- | --- |
| `003` | i386 Mach-O bundle, 378,080 bytes | `d84b41be433e3ab41267a82d69eec2cdc87fe4bbf1f292e7d279fd120f694c3b` |
| `003.rsrc` | Classic resource fork, 2,366,523 bytes | `f189ebbb86ad0132731b1fea3098427f54465f21d377fa387a2cad2b0a4af58c` |
| `Pro Tools.app/Contents/MacOS/Pro Tools` | i386 Mach-O executable, 1,509,920 bytes | `6849d0cf4c607800cbb431003b05c799d72efd7e75bb06a30d20e8e77020755e` |
| `HWC.framework/Versions/A/HWC` | Matching bundled i386 framework | `9290c8d9047ca3235659860aad107dfc1fa6588d41d463ea1272fc24d96898b6` |
| `Pro Tools.framework/Versions/A/Pro Tools` | i386 Mach-O library, 46,679,488 bytes | `f7dba3cd092cb226d78b8139b5bc235b28996b0f6362d05ef5a96da27c594dcb` |

The personality inventory has 1,477 functions including external/thunk
entries. All 1,159 discovered nonexternal/nonthunk bodies exported by the
research script decompiled successfully. Detailed semantic work focused on
the factory/controller, native serializers/decoders, display-character
initialization and output boundary; a successful export does not mean every
DAW action has been understood.

HWC was inventoried and six boundary/text functions were inspected.
The application executable was inventoried and nine selected functions
were inspected. The large Pro Tools framework was identified and its
launch export checked, **not comprehensively decompiled or reviewed**.

## 2. This is the Mac counterpart of the Kessel personality

`003:2E5B0` exports `SOCCreateObject`:

- Object request `12` hex creates properties named `003`, version `10.3.9`.
- Request `76` hex creates the controller.
- Other requests return failure; these numbers are host object selectors,
  not native device commands.

Initialization `1590` resolves bundle identifier
`com.digidesign.personality.003` for localized strings. The controller
constructor `25DA0` calls the HWC base constructor with `(8, 4, -1, 0)`,
installs its Mac vtables and creates a thread labeled `Kessel Meters`.
These are concrete personality/host structures, not another kernel transport.

The factory at `277B0` implements the same ten component classes already
recovered on Windows: ordinary/two-drive switches and LEDs, fader, rotary,
meter, scribble, jog and shuttle. The presence of a class does not establish
a physical LED, an exposed analog preamp control, or that every factory case
is instantiated on the console.

## 3. Native format cross-checks

The inspected Mac methods corroborate the existing formats:

| Function in Mac `003` | Confirmed behavior |
| --- | --- |
| `5070` | Switch decoder takes row from data byte 1 low five bits, column from data byte 2 low five bits, and press state from data byte 2 bit 6 |
| `50A0` | Encoder delta is data byte 2 minus `40` hex; special ID `E` selects jog/shuttle, with shuttle delta minus 8 clamped to -7..7 |
| `52E0` | Fader serializer emits three bytes starting `B0`, with low channel bits and packed ten-bit position |
| `5340` | Fader input reconstructs ten bits and scales using exact double constants 1023 and 16383 before the HWC value conversion |
| `51D0` | LCD serializer emits 15 bytes: `F0 13 02 40`, cell selector, `7F`, high-bit mask, seven seven-bit data bytes, `F7` |
| `5280` | Meter serializer emits seven bytes starting `F0 13 02 10`, with the recovered masked bitplane packing |

The LCD packs source bit 7 of its seven characters into mask bits 6..0,
respectively. Component row/type 6 uses the low selector group; the other
branch adds `10` hex. The serializer is still fixed-width; a shorter visible
string is not a shorter SysEx message.

`30820` has the personality's direct Note On path when the incoming record
contains at least three bytes and its field at offset `10` hex is zero.
Otherwise it calls the stream parser `30C80`. That parser handles running
status, fragmented messages, SysEx completion and real-time bytes. The
matching HWC base method at `HWC:4C740` has a different direct status test
(`A0` family): do not replace the personality override with the base fast
path merely because both accept the same host record type.

This does not newly qualify malformed-input behavior, unusual values or
physical responses. Existing hardware observations remain separate evidence.

## 4. Extended LCD mapping: the useful additional resource

The standalone `003.rsrc` is **not** the localized glyph table.
The table comes from the complete controller bundle:

```text
003.bundle/Contents/Resources/ja.lproj/Localizable.strings
```

The original complete bundle was recovered read-only from the installer's
`Application Files.pkg` payload, then preserved as Desktop
`Pro Tools Research Files/003.bundle`. The executable and companion resource
are byte-identical to the supplied standalone copies. Installer scripts
were not used. The temporary application payload archive was removed.

The chain is concrete:

1. `1590` obtains the 003 bundle.
2. `34D0`, through `3900/39F0`, requests numeric keys from its `Localizable`
   strings table and obtains UTF-8 text.
3. `A490` initializes the display map using **83** localized keys, covering
   decimal **200..282**, with output codes **`80..D2` hex**. The order starts
   with keys 280..282, then 200..279; resource key and glyph code are not
   interchangeable.
4. `29670` packs the source character's bytes into a lookup key. It copies
   fewer than four bytes, so this is not an arbitrary Unicode scalar map.
5. Factory `277B0` attaches the map at `50190` to each scribble object.
6. `2C9F0` passes printable single-byte ASCII `20..7E` through, substitutes
   `?` for unsupported input, and consults the map for multibyte characters.
   It pads the cell with spaces before sending its output message.
7. `51D0` performs the seven-bit wire packing described above.

All eight localized tables contain the 83 requested keys:

| Locale | Contents of the extended-character key set |
| --- | --- |
| Japanese (`ja`) | 83 distinct one-character values |
| English, German, Spanish, French, Korean, simplified/traditional Chinese | The same `?` placeholder for every requested key |

Thus we have located an actual **locale-dependent character-to-glyph source**
and authenticated its consumer. This is not evidence of general Unicode,
Korean or Chinese display support. A replacement should not claim those
features from the mere presence of those localization directories.
The original lookup depends on the active localization and its duplicate-key
behavior; do not silently reinterpret placeholder tables as valid mappings.

Only the interfaces and counts are documented here. No proprietary table
was copied into production. Physical glyph appearance and compatibility
with the user's console firmware still require hardware qualification.

## 5. HWC hands bytes to a host callback

`HWC:4C590 THWC_MidiIOMgr::SendOutgoingMessage` asks the output object to
serialize into a local buffer. For a positive length it creates a MIDI-data
record pointing at those bytes, includes the message's metadata and calls
the registered function at object offset `1C` hex, passing context from
offset `20` hex. There is no direct FireWire transaction in this method.

The correct layering remains:

```text
003 native serializer -> HWC MIDI record -> application-supplied callback
                     -> host MIDI/driver transport -> hardware
```

The examined callback uses a stack-backed byte buffer. Any independent
adapter must consume or copy the bytes during the call, not retain that
pointer for asynchronous transmission. This is an interface/lifetime
observation, not proprietary source reuse.

The host callback implementation and exact endpoint acquisition are not
resolved by inspecting the personality alone. The already recovered Mac
kext, HAL/helper and CoreMIDI paths remain the low-level transport references;
see [kernel/settings](KERNEL_SETTINGS_RESEARCH.md) and
[user-space bridge](USERSPACE_BRIDGE_RESEARCH.md).

## 6. Pro Tools executable versus actual host framework

The supplied `Pro Tools.app` executable is a launcher, not the whole host.
Its `F130` function constructs the private-framework path, loads
**`Pro Tools.framework`**, resolves **`LaunchProTools`**, and invokes it.
The framework name is initialized in `3200`.

The actual exported entry is **`Pro Tools.framework:01B1D3A0`**.
For a further host-ownership/initialization investigation, the useful
Ghidra input is:

```text
Pro Tools.app/Contents/Frameworks/Pro Tools.framework/Versions/A/Pro Tools
```

It is already supplied inside the copied app, so no new Pro Tools installer
is needed. The 45 MiB framework must be distinguished from the 1.4 MiB
launcher when naming/importing Ghidra programs. No activation, license
checks or protected execution paths were modified or executed.

The personality's direct framework dependencies also include Mac
`DAE.framework`, `CFnd.framework` and `DigiPlatformSupport.framework`;
the launcher imports Mac `DSI.framework`. Those exact framework directories
were absent from the copied app's private Frameworks directory and from
`/Library/Frameworks` at inspection time. This does not establish that they
are absent from every installer component or another application-support
location. The similarly named Avid CORE/DIO runtime component BOMs did not
identify those four frameworks; they should not be conflated with them.
Do not substitute Windows DLLs into the Mac ABI.

Priority for further work is the already supplied host framework and matching
Mac HWC, then matching Mac DAE/DSI/platform dependencies if required by a
specific call trace. Trace-library names alone are lower priority than the
authenticated callback path.

## 7. The three firmware candidates are not new Mac firmware

`003.rsrc` is a classic resource-fork container with `TEXT` and `CODE`
resource IDs 24, 25 and 26. All Intel HEX byte counts and checksums were
validated and the addressed images compared with the earlier Windows
`003.dll.rsr`.

| ID | Version label | Unique addressed bytes | Address range | Compared with Windows |
| --- | --- | --- | --- | --- |
| 24 | `v8.0.0.314` | 593,322 | `00000000..00090DA9` | Identical |
| 25 | `v8.0.0.314` | 8,237 | `0000A100..0000EFFF` | Identical |
| 26 | `b7.3.0.116` | 393,216 | `00000000..0005FFFF` | Identical |

Even the HEX record text matches after line-ending normalization. Mac uses
single-byte line endings where the Windows companion uses longer ones;
different payload/container hashes and sizes do not indicate changed
firmware. CODE 25 has the same two EOF records as its Windows counterpart.

These are still firmware-image candidates, not authenticated CPU/boot-stage
assignments. Importing the resource-fork container as an arbitrary CPU's
program will not produce a meaningful firmware decompilation. No processor
selection, flashing or updater implementation is justified by this comparison.

## 8. Verification and limits

Private evidence scripts:

- `verify-mac003-personality.py`: exact hashes, i386 Mach-O file mapping,
  **45,729** unique personality instruction addresses, **376** HWC addresses
  and **892** launcher addresses, all checked against original bytes.
  Also checks fader constants, serializer constants, the glyph-map pointer,
  initializer call counts, eight localized resource sets and host launch export.
- `compare-mac003-resources.py`: resource-fork bounds, HEX checksums/records,
  conflict-free addressed bytes, and exact Mac/Windows image equality.

All checks passed. The scope does not include exhaustive host-framework
semantics, bus-reset recovery, firmware target identification, complete
analog/local-control coverage or a root cause for the zero-DBC cutouts.
No production source, installed build 46 or staged build 47 was changed.

## 9. DigiTrace evidence and limits

The installed Mountain Lion host has Avid's DigiTrace runtime at
`/Library/Application Support/Avid/Pro Tools/Digitrace.framework/Versions/A/Digitrace`,
version `10.3.9f462`, universal i386/x86_64, SHA-256
`c9cb9adb7e4178261cfa016008fd67c84dd9c26c729f3215fde11266c312ea7f`.
Its strings include an `EncryptedFileWriter` class, the `config.digitrace`
tokens and facility names including `DTF_HEDGES`, `DTF_FWOSX_MIDI` and
`DTF_HEDGESFIRMWARE`. These are real trace facilities in this runtime, unlike
the previously suggested, unverified `EnableDigiTrace`, `LogFireWirePackets`,
`DIGI_DEBUG` and `PT_VERBOSE_FIREWIRE` names.

The Pro Tools 10.3.9 app's stock `config.digitrace` is present both in the
preserved app copy and on the host; both files have SHA-256
`329e3c3d28f1075152942050c27f52cacdb5d78d0a5804cb95defec41e308003`.
It sets a ten-file limit and enables 14 facilities to file, including
`DTF_ALLCOMMANDS`, `DTF_DAE_ERRORS`, `DTF_DAE_HOSTDEVICE` and
`DTF_MACHINE_CTL`. It does **not** enable `DTF_HEDGES` or `DTF_FWOSX_MIDI`.
The presence of `DTF_ALLCOMMANDS` does not prove that native surface MIDI or
FireWire packets are logged.

There is a concrete HWC-side diagnostic lead. In the bundled HWC binary,
`THWC_Controller::SyncAnalogColorMasterDriveValueScribble` at `0x2E8B0`
contains formatted strings for `currentVal`, `shiftedCurrentVal` and
`adjVal`; its disassembly guards indirect logging calls before formatting
those values and later calls `THWC_Scribble::SetString`. This establishes
instrumented host-side scribble/value diagnostics, but not their facility
mapping, whether the trace callbacks are active in this release, or whether
they record serialized MIDI or device feedback.

The Avid [AAX SDK DigiTrace guide](https://learn-cdn.avid.com/AAX_SDK_2p1p1/Documentation/Doxygen/output/html/a00277.html)
states that Pro Tools release-build logs are encrypted. Static Ghidra analysis
of both framework slices resolves what that means for this release: the
`EncryptedFileWriter` implementation uses a reversible, position-dependent
XOR mask, not a Keychain-held secret or a call to a standard cryptographic
provider. The framework's declared dependencies are CoreServices, Carbon,
libstdc++, libSystem and CoreFoundation; its inspected imports contain no
Security/CommonCrypto/OpenSSL, Keychain or decryptor APIs.

The verified non-append file format is:

1. The writer takes `mach_absolute_time() % 255` as a one-byte seed and writes
   that seed as the first raw byte of the file.
2. It derives the one-byte XOR multiplier as `(seed * 0x42) & 0xff`.
3. For each later byte at absolute file offset `n` (starting at 1), it stores
   `plain[n] ^ ((multiplier * (n & 0xff)) & 0xff)`.

The inverse is the same XOR operation. The 64-bit Mach-O's
`FUN_00008370` selects the `EncryptedFileWriter` vtable (its RTTI name is in
the binary); the trace path creates it in `FUN_00001a20`. Its `FUN_0000a410`
open method writes the seed, and `FUN_0000a3d0` applies the mask before the
raw `fwrite` path. The 32-bit slice independently implements the same
operations in `FUN_0000b9f0` and `FUN_0000b980`. No external key file or
Keychain entry is needed for these default non-append logs.

The stock config omits `Append`, whose documented default is false. Append
mode is a caveat: the analyzed open path reads the first seed byte and seeks
to end but does not apply the fresh-file `* 0x42` derivation before later
writes. Do not assume one continuous transform correctly decodes files
created with append enabled without separately validating that case.

Validation used a copy of the recent host log
`Pro_Tools_2026_10_31_21_45_15.dlog`; the decoded bytes began with the
expected `\n\n*** Digidesign Session Trace for:` header. Only targeted records
were inspected. They include `PBEngine: deck type = "Avid 003"` and
`Control Surface Present: [Unknown product name]`. The plaintext was decoded
in memory and not saved over the encrypted original. These records establish
003 detection/presence logging, not the contents of outgoing control-surface
feedback. No configuration, preferences, running process, driver or hardware
state was changed.

### Existing log inventory (2026-11-01)

The host currently has eight `.dlog` files under
`~/Library/Logs/AvidLogFiles`: four from 2013 and four from the 2026-10-31
Pro Tools run, totaling about 275 KB. The seed/XOR transform produced the
expected DigiTrace header for all eight. A targeted in-memory scan found
003 device/deck detection and control-surface-present records in the older
2013 log and across the four newer logs; it did not reveal native MIDI
feedback records. The newest 2026 log had grown since an earlier copy was
made. After Pro Tools was closed on 2026-11-01, the process was absent and
the newest log was stable at 70,797 bytes. Its encrypted snapshot matches
the host file by SHA-256; decoding in memory confirmed the expected header
and an unchanged 67,352-byte prefix versus the earlier copy. The added 3,445
bytes contain 30 records, including session closure and DSP-cache cleanup,
but no new control-surface, MIDI, FireWire, or fader events. The full log
still contains no targeted native MIDI feedback records. The stock
configuration already produces release `.dlog` files automatically;
additional Hedges/FireWire-specific coverage would require separately
verifying and enabling the relevant facilities. No capture configuration
or host state was changed.
