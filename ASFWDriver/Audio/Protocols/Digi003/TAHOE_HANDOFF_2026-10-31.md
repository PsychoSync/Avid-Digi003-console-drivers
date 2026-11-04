# Digi 003: Sequoia discoveries and Tahoe continuation handoff

Prepared 2026-10-31 after investigating the working original Avid driver on
Sequoia. This report supplements the earlier Sequoia handoff and the linked
research; it does not replace their evidence or qualify a new driver build.

## 1. Start here on Tahoe

Continue the **existing dirty checkout**, not a fresh clone. Extensive tracked
changes and untracked Digi003 source, tests, tools and research remain there.
This session changed research documentation only; it did not build, install,
activate or modify driver/app source.

Workspace while booted in Sequoia:

```text
/Volumes/Tahoe/Users/anthonygillis/ASFireWire-Digi003
```

Expected workspace when booted in Tahoe:

```text
/Users/anthonygillis/ASFireWire-Digi003
```

Recheck the actual path, OS, active driver and installed binary after boot.
Do not reuse historical PIDs or assume the registered extension is the desired
build. APFS Data-volume resolution may require `/Volumes/Tahoe - Data/Users/...`
when accessing Tahoe from another OS.

Recommended initial read-only checks:

```bash
sw_vers
git --no-pager status --short
systemextensionsctl list
```

Then inspect device/controller ownership and the installed/running driver
version/hash. Never activate ASFW alongside the working Avid controller owner.
Do not discard existing changes or manually edit the generated Xcode project:
`project.yml` remains the source of truth.

## 2. Working Sequoia baseline

Observed during this session, not a claim about the next boot:

- macOS Sequoia **15.7.9**, build **24G830**, x86_64h iMac20,1.
- Apple IOFireWireFamily **4.8.3** and Avid
  `com.avid.driver.firewire.00family` / `Avid00Family` **11.2.1**.
- Avid owned the attached 003; `systemextensionsctl list` showed zero extensions.
- Runtime ioreg observations showed **48 kHz**.
- The owner reported an hour of music playback without a single audible cut.
  This is a useful baseline, not a controlled wire-level qualification.
- No raw isochronous traffic capture was obtained. Unified logs expose
  lifecycle and audio-level telemetry, not complete packet bytes or timing.

Authenticated original kernel binary SHA-256:

```text
1b39bc9ce7838b7bd2a3e323f77526b1ca48411635f60d8cabc0ff17b3b26a6f
```

## 3. Audio scheduling: strongest implementation lead

See [kernel cadence research](KERNEL_SETTINGS_RESEARCH.md#packet-cadence-framing-and-dbc).
These are static findings from the original Avid implementation, not a captured
on-wire trace:

| Rate | Full-data frames | FDF | Fallback base / fraction | Configured callback slots |
| --- | --- | --- | --- | --- |
| 44.1 kHz | 8 | 1 | 5 / `0x626` | 374 |
| 48 kHz | 8 | 2 | 5 / `0xBEA` | 344 |
| 88.2 kHz | 16 | 3 | 10 / `0xBFE` | 188 |
| 96 kHz | 16 | 4 | 11 / `0xBEA` | 173 |

- TX chooses full-data blocks or eight-byte CIP-only no-data packets.
- Full-data SYT is `0`; no-data SYT is `FFFF`.
- TX DBC starts at zero and advances by 8/16 **only for data**. No-data preserves it.
- Start resets phase, fallback accumulator and DBC.
- RX frame counts come from actual received packet length, not assumed TX size.
- TX consumes shared RX frame counts only when the available entry count covers
  the **whole callback batch**, and `param_2 == false`. Otherwise it uses
  fallback without consuming the RX queue.
- If eligible RX backlog exceeds three batches, the read cursor moves to
  `write - batch - 4`.
- Preparation ends at its slot limit or **2048 prepared audio frames**. The
  frame budget advances only when a full-data packet is emitted.
- `AdjustOutputDCL` rewrites jump labels for unfilled slots. A configured
  callback slot is therefore not automatically an observed on-wire cycle.

**Important correction to early cadence reasoning:** short phase-only examples
such as `[8,8,8,0]` or `[6,6,6,6]` producing `DDD-` do not establish sustained
cadence. The early 32-cycle fallback results are exploratory, not golden tests.
Model startup, batch eligibility, frame budget, queue backlog and DCL jumps
before promoting a sequence to a conformance test.

The previously inspected ASFW build-50 path used independent nonblocking TX
(normally six frames per cycle at 48 kHz, data SYT `FFFF`). Matching average
throughput is not equivalent to matching Avid packetization. Re-read current
source before changing it; other work may have progressed.

Preserve owned PCM, ordered stateful DOT transformation and immutable packets
already handed to OHCI. Keep audio/CIP knowledge out of transport.

## 4. DBC mismatch: kernel behavior known, host consequence unknown

Avid RX signals a device error, rebases expected DBC to the observed value,
and continues processing the mismatched packet. This **does not prove**
that the complete Avid stack ignores the error or keeps audio running.

The kernel has a separate user-client **selector 7**:

- `SignalDeviceError` stores an error and signals an engine callback.
- `EntryProToolsErrorReport` reaches `ReportErrorsToClient`.
- Reporting returns and clears the stored error.

The installed Avid MIDI plugin's examined x86_64 scalar-call sites use
selectors **500 (StartMIDI)** and **501 (StopMIDI)**. No selector-7 call was
found in those sites. A generic async notification wrapper exists, but its
error-specific target/reaction was not established.

**Still unresolved:** which host component consumes the error and whether it
causes a stop/restart. Do not weaken ASFW RX validation merely because the
kernel rebases DBC. Trace the host consequence and intended recovery first.

See [MIDI/user-client research](KERNEL_SETTINGS_RESEARCH.md#midi-control-transport-and-user-client-boundary).

## 5. MIDI publication and native control surface

The original kernel establishes:

- Output endpoints: Port 1, Port 2, **Port 3 (Control)**.
- Output metadata stream IDs: **`[0, 1, 7]`**.
- Receive stream 0 maps to input port 0; stream 7 maps to input port 1.
- Thus the control route is the **second input** and **third output**, both
  carrying metadata stream 7.
- Metadata encodes one or two MIDI bytes in eligible full-data packets.
- Input/output queues are mapped through the original user client.
- MIDI startup shares engine lifecycle coordination; it is not evidence for
  a completely independent async FireWire transport.

Do not conflate stream ID 7, DAE logical port 7, CoreMIDI endpoint indices,
FireWire isoch channels, or command-line tool port arguments.

The Sequoia screenshots corroborated MIDI Studio publication and Port 3
(Control), including a displayed control-port MIDI In/Out. They did **not**
reveal new button, LED, fader, LCD, handshake or SysEx bytes.

Keep native Console protocol, MIDI Map A/B and MCU/HUI distinct.
See [native protocol](NATIVE_PROTOCOL.md) and
[Mac host routing](MAC_HOST_RESEARCH.md).

### Logic MIDI playback incident: corrected diagnosis

The owner reported faders moving, many LEDs illuminating, then an audio cut
during MIDI-file playback. Read-only log inspection found:

| Local time, 2026-10-31 | Evidence |
| --- | --- |
| 15:05:27 | 003 output RMS approximately -24 dB |
| 15:05:37 | Output RMS approximately -106 dB |
| 15:05:47 and 15:05:57 | Output RMS at the -120 dB floor |
| 15:05:57.588 to .598 | Logic reported stopped then started on the same audio route |
| 15:06:07 and 15:06:17 | Output RMS returned to approximately -22 to -24 dB |
| 15:06:19.547 | Logic began normal, approved application termination |
| 15:06:19.660 | CoreAudio context stopped after 230,274,432 frames, error 0 |
| 15:06:19.846 | Kernel audio-engine state changed from running to stopped |
| 15:06:25 | MIDI Server exited |

Kernel teardown showed selector `0x4` stopping the client / setting online to
zero, followed by selector `0x1` buffer unregister calls, all returning zero.
The approximately 80-minute CoreAudio context lifetime does not guarantee
continuous audible output or exclude earlier faults.

**The owner's subsequent correction is the key conclusion:** MIDI playback
had turned on **Aux In 7/8**; pressing the Aux In button restored sound.
Treat this incident as a reported monitor-routing change, **not an established
transport crash or DBC regression**.

No matching Logic, MIDI Server, CoreAudio, Avid or kernel crash report, panic,
reboot, explicit transport failure or device disconnect was found in the
inspected interval. Absence of logged errors does not prove no error occurred.
Host output-meter readings do not prove audio reached the physical outputs.

The owner suspected corrupted MIDI. No message capture establishes corruption,
the exact activating event, or whether the traffic was valid but misrouted.
No new Aux command bytes were decoded. Do not infer a command encoding from
this incident or equate an input switch address with an output command.

Most useful follow-up: passive capture of the same MIDI-file playback, with
timestamped routing/mode information and physical button observations. Verify
the destination is the intended physical MIDI endpoint rather than the control
surface. Do not send speculative commands to reproduce the issue.

## 6. Sample format and unavailable helper

### 24-bit display versus storage width

Screenshots showed **18 inputs / 18 outputs, 24-bit Integer, 44.1 kHz,
Internal clock**. The separate runtime observation was 48 kHz.
Do not merge these into one simultaneous configuration.

24-bit sample precision can occupy 32-bit storage; Audio MIDI Setup display
alone does not establish packing. Current inspected ASFW graph source advertises
packed native float32, but the actual loaded Tahoe format was **not verified**.
Do not change HAL advertisement solely to make its label match the screenshot.

### Avid helper cannot launch on this Sequoia host

`/Library/Application Support/Avid/LaunchdDaemon` is a thin i386 executable.
Kernel logs reported an unsupported 32-bit executable; launchd's
`com.avid.00family.helper` was inactive with last exit 78 (`EX_CONFIG`).
The MIDI plugin has an x86_64 slice and the audio kernel driver remained active.
The helper's failure is not established as the cause of the Aux incident or
any playback failure. Full host-side error handling remains an open research
question.

## 7. Prior Tahoe state: historical, not revalidated here

The earlier handoff records installed build **50**, owner-confirmed playback,
410 selected tests passing and an x86_64/arm64e build. Those are **prior-session
results**, not tests rerun during this Sequoia session.

Historical build-50 driver SHA-256:

```text
8442931025b81136d51ebc9090d22c2fadfc9bce2c34174925b76af4643e2cf4
```

Historical candidate and rollback:

```text
build/digi003-candidate50/ASFW.app
build/digi003-deployment50/Installed-before-build50.app
build/digi003-deployment50/deployment.json
```

Build 50 already addressed bounded HAL playback timeline gaps/overlaps while
preserving strict FIFO submission and already-owned samples. Do not replace
that fix with a cadence change or assume it solved all DBC faults.
See [audio lifecycle research](AUDIO_LIFECYCLE_RESEARCH.md) and
[stop/restart research](STOP_RESTART_RESEARCH.md).

## 8. Recommended Tahoe work order

1. Confirm boot environment, ownership, build identity and playback baseline.
   Preserve the dirty checkout; consider a user-approved checkpoint commit
   before another large implementation change.
2. Re-read the authenticated scheduling exports and their callers. Build an
   offline model covering the complete scheduling loop, not only phase math.
3. Add focused tests for startup, fallback, queue eligibility/backlog,
   data/no-data DBC and the frame-budget boundary. Keep experimental selection
   default-off; do not impose Digi behavior on other device families.
4. Design the full seam/lifetime-safe implementation before hardware testing.
   Keep RX-informed scheduling/content logic in audio, not OHCI transport.
   Do not mechanically port Avid's legacy DCL internals into modern transport.
5. Leave the RX error-policy change blocked until host recovery semantics are
   established. Instrument the actual fault rather than silently ignoring it.
6. Batch hardware validation after offline tests/build: start with 44.1 kHz
   because prior faults were observed there, then 48 kHz, sustained playback,
   system-sound coexistence, stop/restart and recovery. Record actual coverage.
7. Treat native-surface/MIDI endpoint work as a separate investigation. Resolve
   routing and protocol modes before allowing ordinary MIDI-file events onto
   the control route.

Repository commands for future validation, **not run in this session**:

```bash
./build.sh --test-only --test-filter Digi003
./build.sh --no-bump
```

Choose additional focused suites for any shared audio/transport changes.
Host tests cannot validate DriverKit queues, real DMA, hardware timing or
physical monitor routing.

## 9. Evidence locations and operating constraints

The earlier handoff and original export directory are on Tahoe's user volume:

```text
/Users/anthonygillis/.copilot/session-state/365e290c-e244-4e41-9579-f74b98dd0f66/files/SEQUOIA-HANDOFF.txt
/Users/anthonygillis/.copilot/session-state/365e290c-e244-4e41-9579-f74b98dd0f66/files/mac003-kernel/
```

Prefix `/Volumes/Tahoe` while accessing them from Sequoia.
Key export files: `0001048a.txt` (TX callback), `00010bd8.txt` (RX callback),
`000102a4.txt` (TX Start), `000102d2.txt` (parameters), `00002a7e.txt`,
`00002a08.txt`, `000029a6.txt`, `00006acc.txt` (error path).
Read the surrounding setup/caller/jump logic, not isolated instructions.

This Sequoia chat's checkpoints are at:

```text
/Users/psychosync/.copilot/session-state/834fab04-16db-4fc2-8dd9-b415cddf6083/checkpoints/
```

That is a **Sequoia** path and may not resolve directly after booting Tahoe.
This repository report is the durable cross-boot summary. Temporary log-output
files under `/var/folders/...` are not a reliable handoff archive; the relevant
timeline and qualifications are preserved above.

For unified-log capture use `/usr/bin/log` explicitly, with `--info --debug`.
For ASFW DriverKit messages filter message prefixes, not a guessed dext process
name. ASFW ring tools cannot capture traffic owned by the Avid driver.

The owner authorized deep investigation, including disruptive experiments,
but none were performed in this session. Obtain readiness for a bounded
hardware test; motor tests require explicit permission and hands-clear
confirmation. Do not deliberately crash the host, alter unrelated installations,
or send unverified surface feedback while audio is unhealthy.

Use original/reference code as behavioral evidence, not code to copy.
The private checkout has an existing GPL playback-code licensing situation:
preserve [NOTICE](../../../../NOTICE) and do not claim the combined work is
Apache-only or ready for unrestricted distribution. Do not redistribute
proprietary binaries or decompiler listings.

**Bottom line:** enough evidence exists to design a scoped, default-off Tahoe
cadence candidate, not a complete Avid-equivalent driver. The biggest remaining
audio questions are full sustained scheduling and host error recovery. The
Logic/Aux incident is a routing clue, not proof of corrupted MIDI or a newly
decoded proprietary command.
