# Digi 003 candidate 49: original-style audio lifecycle

## Scope and evidence

This candidate compares the working build-48 transport with the authenticated
Mac `Avid00Family` 11.2.1 implementation. It is a **staged-only experiment**;
installed and active build 48 must remain untouched. It is not a complete
reimplementation of the Avid engine or a confirmed fix for the periodic
zero-DBC faults.

Original x86_64 Mach-O SHA-256:
`1b39bc9ce7838b7bd2a3e323f77526b1ca48411635f60d8cabc0ff17b3b26a6f`.
Function addresses below identify the previously exported decompilation and
assembly. See [kernel research](KERNEL_SETTINGS_RESEARCH.md) for the register,
framing, scaling and channel-map evidence, and
[build-48 stop/restart research](STOP_RESTART_RESEARCH.md) for the captured
fault timeline. The host framework, generic Windows engines and DirectIO
packet-buffer builders are not substitutes for an authenticated 003 wire path.

## Comparison

| Area | Build 48 / original ASFW approach | Authenticated Avid Mac approach | Candidate 49 |
| --- | --- | --- | --- |
| Prepare | Command 3, clear channel register, fixed 50 ms delay, rate write/readback | `11CC6`: command/status `(2,0)`, rate, channels | Uses `(2,0)` before rate/channel programming; preserves rate and internal-clock validation |
| Enable | Read state; countdown commands with 20 ms sleeps | `11CC6`: `(1,1)` before host DCL start | Uses `(1,1)` before shared host start |
| Stop | Stop host RX/TX, command 3, channel clear, 50 ms sleep | `11DAC`: `(0,0)`, shared transport stop, `(3,3)` | New pre-host-stop phase `(0,0)`; final `(3,3)` after host RX/TX stop; no channel clear or fixed 50 ms delay |
| Status wait | Fixed settling/countdown | `13178`: read state, 5 ms polling, up to 50 sleeps; timeout return ambiguous | Explicit 250 ms deadline including command write and status reads; polls about every 5 ms, returns timeout/error/cancellation |
| Host transport | DriverKit/OHCI owned buffers and callback joins | Legacy kernel FireWire DCL programs, future-cycle scheduling | Retains DriverKit transport and memory ownership; not a line-for-line DCL port |
| TX geometry/cadence | Nonblocking rate cadence; normally six frames/cycle at 48 kHz, data SYT `FFFF` | `1048A`, `10332`, `14EA8`, `10E9E`: full blocks of 8/16 frames, SYT 0; header-only SYT `FFFF`; DBC advances only for data | Unchanged; blocking/synchronization migration is not part of this candidate |
| TX scheduling source | Independent host-rate producer | `1048A`: consumes synchronization counts when eligible; otherwise uses an accumulator; phase decides full/no-data packets | Unchanged; a fixed alternating full/empty pattern would not reproduce the original |
| PCM/transform | Signed 24-bit MBLA, metadata first, stateful byte +2 DOT in ordered TX preparation | `11F3C`, `177B9`: 2^23 scaling, MBLA `40`, skip metadata, stateful transform reset at start | Unchanged; existing producer reset and ordered immutable encoding retained |
| Channel order | Codecs serialize/decode PCM in wire order unless an explicit capture map is supplied | Original host channel order explicitly remaps S/PDIF and ADAT slots | Unchanged; do not equate matching slot count with matching original logical channel numbering |
| RX frames/errors | Actual payload-length decoding; strict DBC continuity; fault triggers host recovery | `10BD8`: actual-length frame count; mismatch signals a device error and resynchronizes | Unchanged; external effects of original `SignalDeviceError` are not fully traced, so no zero-DBC acceptance workaround |
| MIDI/LCD/motors | Existing native control queue | Separate stream-7 MIDI/control transport | No new messages, ownership switches, firmware commands or motor traffic |

The original input default wire-slot map is
`[-1,0,1,2,3,4,5,6,7,16,17,8,9,10,11,12,13,14,15]`;
its output host-to-wire map is
`[1,2,3,4,5,6,7,8,11,12,13,14,15,16,17,18,9,10]`.
Changing ASFW's exposed ordering requires separate channel-by-channel
qualification and corresponding channel labels, not just editing a codec loop.

## Isolation and failure behavior

`ASFW_DIGI003_AVID_LIFECYCLE` defaults to **0** in the header and XcodeGen
specification. Candidate 49 explicitly sets it to **1**, together with
`ASFW_ENABLE_DIGI003_EXPERIMENTAL=1`. Ordinary builds and the installed build-48
binary retain their existing behavior. Unit tests select the lifecycle
explicitly to cover both recipes without changing legacy expectations.

The new shared `FamilyDriver` hook is called only by an opted-in host-first
stop policy. Other families retain their existing golden traces. The Digi host
session forwards the hook without unbinding its borrowed audio source,
closing admission or resetting producer state while callbacks are live.

Pre-stop failure is reported, but does not skip RX/TX shutdown or final device
stop. Failed final stop retains current-generation IRM reservations for retry;
a changed route uses local reset cleanup. Prepare/enable failures preserve the
primary error and attempt final stop only while the route is current and
teardown has not cancelled it. Failed cleanup cannot claim the device is idle.
Owned timed-out register commands are cancelled/fenced; late completion cannot
continue the sequence. The final cleanup attempt has its own bounded deadline.

`[Digi003Register]` records attempted quad writes, value, generation and result.
`[Digi003Handshake]` records successful command/expected/observed status and
status-mismatch timeouts. Read/write errors and cancellation use the existing
explicit error logging. `[StopTrace] stage=device-quiesce` brackets the new
phase before `host-rx`, `host-tx`, and final `device`.

## Build and stage

From the repository root, generate the project from `project.yml`, then:

```sh
xcodebuild -project ASFW.xcodeproj -target ASFWDriver -configuration Debug \
  -sdk driverkit -disableAutomaticPackageResolution -skipPackageUpdates \
  CODE_SIGNING_ALLOWED=NO ASFW_ENABLE_DIGI003_EXPERIMENTAL=1 \
  ASFW_DIGI003_AVID_LIFECYCLE=1 CURRENT_PROJECT_VERSION=49 \
  OBJROOT=build/digi003-production49/obj \
  SYMROOT=build/digi003-production49/products -jobs 4
```

The staged app is `build/digi003-candidate49/ASFW.app`. It reuses the build-48
host executable, updates app/embedded-driver bundle version to 49, and embeds
the new universal driver. Ad-hoc signing preserves the existing entitlements;
strict/deep verification, architectures, bundle versions, build flags and
unchanged installed/active build-48 hashes must be checked before delivery.
This is not an installation or activation command.

### Verified staging result

- **391/391** selected offline tests passed, including 11 explicitly selected
  Avid-lifecycle cases and the shared-session stop/reset and golden-trace tests.
- Driver build succeeded for **x86_64 and arm64e**. Existing analyzer warnings
  remain in SCSI reference counting, post-reset timing and AV/C stream ownership;
  no lifecycle build error or new warning was reported.
- App and embedded driver report bundle version **49**. Strict/deep signature
  verification passed; entitlements match candidate 48 and the host executable
  matches after stripping signatures from temporary verification copies.
- Both compile-response records explicitly enable the two candidate flags.
- Signed candidate-49 driver SHA-256:
  `1bad3ee26ef24e1e384150b456dbe69e560deb7274a54b256fccd2670468a258`.
- Installed, active-extension and staged candidate-48 driver hashes all remain:
  `4a1f3e0a347ace0888d8305805d121690ea4807b00082ce46305a442849e7737`.
- `build/digi003-candidate49/verification.json` records the checks and log paths.
  No installation, activation or hardware traffic was performed.

## Offline and future hardware qualification

Tests cover two complete original-style cycles and exact command ordering,
delayed status, timeout, read failure, held transaction/late completion,
cancellation, stale route, enable failure, incomplete final cleanup and retry.
Shared-session tests cover the pre-host-stop ordering, failure continuation,
retained reservations and reset cleanup. Existing Digi packet, host-session
and other-family golden traces must continue to pass.

Hardware qualification remains pending and requires separate authorization
to install/activate. Capture register/status and stop-stage logs during
start/stop/restart, verify audible playback and capture, then compare the
zero-DBC fault rate over a sustained run against build 48. No source comparison
or offline test establishes that this change fixes the cutouts.

The next major authenticity gap is RX-informed blocking TX scheduling,
including startup phase, no-data eligibility, drift behavior and integration
with immutable OHCI preparation. Do not claim it is solved by this lifecycle
candidate.

## Post-reboot hardware result: 2026-10-27

The owner rebooted and reported music playing. Read-only inspection verified
build 49 activated/enabled, its running extension binary matching the signed
candidate hash above, and the controller registered/matched/active. The
current stream uses 44,100 Hz with 18 PCM channels and 19 wire slots.

The retained ring starts at sequence 1, so the startup and subsequent lifecycle
events remain available. It contains two successful initial starts and one
ordinary stop before observation. The stop executes `(0,0)` before host RX/TX
shutdown and `(3,3)` afterward; all statuses succeed. The full session stop is
about 12 ms in this trace, versus the previous fixed-delay recipe. These log
durations do not measure an audible gap.

A 60-second passive receive/control capture returned 479,990 records, zero
overwritten packets during capture, zero contention drops and zero decode
errors. No decoded surface events were observed. The status ring's cumulative
overwrite counter is expected for a continuously populated bounded ring;
it is not the capture-loss counter. No control output was sent.

Extended passive observation then caught two zero-DBC faults:

| Driver monotonic time | Expected / observed DBC | Iso/DMA bytes including CIP | Audio frames | Session running again after fault |
| --- | --- | --- | --- | --- |
| 600.078232143 s | 71 / 0 | 312 / 312 | 4 | about 119 ms |
| 611.111282040 s | 47 / 0 | 236 / 236 | 3 | about 124 ms |

Each packet has OHCI completion `8451`, matching wire/DMA lengths and nonempty
PCM (`4000003b` and `40fffeac` first sample words respectively). Thus these are
not header-only packets. Both trigger the existing receive fault and CoreAudio
recovery; all four original-style handshake pairs succeed during each cycle.
Stop summaries show `txUnderruns=0`, `criticalGaps=0`, and `exhausted=0`.
No additional reject appears before the final saved ring at roughly driver
time 857.5 s. This short interval cannot establish a long-term fault rate.

**Conclusion:** the command/status lifecycle is hardware-demonstrated, including
automatic recovery, but it does not eliminate the periodic zero-DBC fault.
Capture functionality, channel mapping, other rates and surface output were
not newly qualified in this pass. No forced stop, rate change, installation,
activation, display write or motor command was performed.

Raw evidence is preserved in the session files as
`build49-postreboot-ring-start.txt`, `build49-postreboot-ring-end.txt`,
`build49-postreboot-ring-sustained.txt`, and
`build49-postreboot-baseline.jsonl`; the deployment record contains the
absolute evidence-directory path.

## Output no longer starts: 2026-10-27, approximately 12:42

The owner reported that selecting the 003 for sound output no longer worked.
Read-only inspection found build 49 still activated/enabled with the same
running PID 458, and the controller, audio nub and audio driver still
registered/matched/active. The device remains advertised at 44,100 Hz.
This is not evidence of physical disappearance or a driver-process crash.

The retained ring spans sequence 23084-62801. Its oldest record already
contains `Digi003Handoff failure=1`, followed by repeated `HAL owned handoff
failed` messages. In `Digi003PlaybackFifo.hpp`, value 1 is `OutOfOrder`:
the submitted HAL first-frame position does not match the queue's expected
write end. The initiating mismatch and any preceding RX fault have been
overwritten; do not infer their cause or attribute the incident to LED tests.

At driver time 11493.880419 s, stop begins the candidate-49 pre-host
command-0/status-0 phase. The command write succeeds and multiple status
transactions complete, but the handshake does not complete before its
250 ms deadline; the final read reports timeout with a late response.
The intermediate state values are not logged, so their exact values are
unknown. Host RX/TX stop then succeeds. Final command 3/status 3 succeeds
at 11494.154941 s and host IRM releases complete. The earlier timeout is
preserved as the overall stop result.

`ReleaseWireTransport` stores that error in `transportStopStatus`, retains
local TX mappings and logs that it is refusing rate/start work. Subsequent
`StartIO` calls return that stored timeout before attempting a new device
handshake. The recorded starts at driver times 11521.737, 11546.207,
11553.577 and 11577.130 s all fail immediately. CoreAudio reports failed
device start with `0xe00002d6` and the secondary HAL error `0x77686174`.

Thus the immediate output-selection blocker is an unrecovered failed-stop
latch following a pre-stop timeout, despite successful final device stop.
The earlier out-of-order playback handoff is a separate upstream failure
requiring investigation. A fix must distinguish proven complete cleanup from
uncertain device/host cleanup without simply suppressing errors or dropping
mapping-lifetime safety. The callback error flood also obscures the first
failure and warrants bounded diagnostics.

Evidence files: `build49-output-failure-ring.txt`,
`build49-output-failure-ioreg.txt`, and `build49-output-failure-system.log`
in the existing session evidence directory. No driver/CoreAudio restart,
device reset, hardware write, installation or activation was performed
during this inspection.

## Live recovery without reboot: 2026-10-30

With explicit owner approval, CoreAudio was restarted through native macOS
administrator authorization (PID 234 replaced by 29494). The driver remained
PID 458 and new CoreAudio start attempts still failed with the stored timeout;
restarting CoreAudio alone did not clear the driver latch.

With separate approval, ASFW app deactivation stopped the old driver and
reactivation requested build 49. After the owner approved the extension in
macOS, build 49 became activated/enabled in fresh PID 30291. The 003 was
republished and the owner confirmed that sound works again. The new driver
binary SHA-256 matches candidate 49:
`1bad3ee26ef24e1e384150b456dbe69e560deb7274a54b256fccd2670468a258`.
No reboot, forced driver termination, source change or new build was needed.
This is a recovery workaround, not a fix for the handoff fault or stop latch.

Evidence in the existing session directory:
`build49-coreaudio-recovery-before-20261030.txt`,
`build49-coreaudio-recovery-after-20261030.txt`,
`build49-driver-recovery-after-20261030.txt`, and
`build49-driver-recovery-playback-20261030.txt`.

## Freeze correlated with system sounds: 2026-10-30

After live recovery, the owner reported two remembered freezes coinciding
with system sounds, including a file-copy sound, and confirmed the device was
frozen again. This is a reported trigger correlation, not proven causation.
Read-only capture preserved the new driver's ring from sequence 1 through
29191, including the first handoff failure (unlike the earlier overwritten
capture). No sound was deliberately triggered and no reset was performed.

At sequence 5048, driver time 289035.636381345 s, the FIFO reports
`failure=1` (`OutOfOrder`). The rejected HAL block starts at frame 3607657
with 512 frames. TX then reports producer-fault status and a fatal stop,
with underruns=0 in that record. The preceding captured records show ongoing
TX preparation and hardware timestamp updates. The expected FIFO frame and
the responsible CoreAudio client are not recorded at this failure, so the
exact discontinuity and attribution to a system sound remain unresolved.
Do not assume this new freeze has already reached the earlier stop-timeout
latch; the captured immediate failure is the playback handoff/TX fatal stop.

Evidence: `build49-system-sound-freeze-ring-20261030.txt` and
`build49-system-sound-freeze-coreaudio-20261030.log` in the session directory.

### Source-only handoff correction

The production HAL adapter previously passed every callback straight to the
strict contiguous FIFO. Its `firstFrame == written` requirement turns any
HAL timestamp gap, overlap or duplicate into `OutOfOrder`, which the driver
promotes to a TX fatal fault. The generic playback ring already recognizes
discontinuities; the private Digi003 owned path had no corresponding policy.

`Digi003ProductionTx` now uses an explicit timeline-aware FIFO submission:

- Forward gaps are filled with PCM zero at their absolute frame positions.
- Overlaps append only the previously unpublished suffix. Existing owned
  samples, including ones already being read, are never overwritten.
- Entirely stale/duplicate ranges are logged and do not republish samples.
- Capacity checks include the gap; oversized jumps, overflow, invalid views
  and insufficient capacity still fail explicitly without partial writes.
  This does not support arbitrary-sized timeline jumps.
- The packet producer, wire frame positions, DBC cadence and continuous DOT
  state are unchanged; there is no live FIFO reset or packet mutation.
- HAL discontinuity diagnostics include expected/observed frame positions.
  After a fatal handoff, subsequent callbacks return failure without
  resubmitting to the stopped producer or flooding the log with the same
  fatal event. The first fatal log now includes its handoff error code.

The original strict FIFO API remains unchanged for ordered callers.
Six new regression cases cover gap/overlap/duplicate ownership, ring wrap,
transactional failure and overflow, concurrent discontinuous submission,
four-rate packet-byte/DOT comparison against an absolute-frame oracle, and
the actual driver callback's nonfatal discontinuities and single fatal latch.
All 28 targeted handoff/production/shared-TX tests and the expanded 234-test
Digi003/shared-TX selection passed. Host tests compile the modified driver
callback; a new deployable DriverKit bundle has not been built or installed.

This fixes the unconditional fatal handling of bounded HAL discontinuities,
not the unproven system-sound trigger, the separate failed-stop recovery latch
or the RX zero-DBC faults. Hardware reproduction and audible validation remain
pending owner readiness and deployment approval. The running build 49 has not
been reloaded or modified during this source-only investigation.

## Build 50 deployment: 2026-10-30

The owner subsequently authorized a local build, replacement and activation.
The DriverKit target built successfully for x86_64 and arm64e with
`ASFW_ENABLE_DIGI003_EXPERIMENTAL=1`, `ASFW_DIGI003_AVID_LIFECYCLE=1`
and bundle version 50. The 410-test Digi003/shared-TX/session selection passed.
Existing SCSI ownership, post-reset dead-store and AV/C ownership analyzer
warnings remain. No new handoff compile error was reported.

The candidate reuses build 49's host executable code, embeds the new driver,
preserves app/driver entitlements and passes strict/deep ad-hoc signature
verification. Candidate:
`build/digi003-candidate50/ASFW.app`. The previous installed app is preserved
at `build/digi003-deployment50/Installed-before-build50.app`.
Signed build-50 driver SHA-256:
`8442931025b81136d51ebc9090d22c2fadfc9bce2c34174925b76af4643e2cf4`.

App deactivation stopped build 49 without reboot; the verified candidate
replaced `/Applications/ASFW.app`. After owner approval, build 50 became
activated/enabled in PID 44817 at
`/Library/SystemExtensions/368322E6-0141-4586-843C-73097ED12A9C/net.asfw.driver.dext`.
Its hash/signature/version match the staged candidate. The controller attached,
the ring records successful lifecycle handshakes, and the owner confirmed
ordinary music playback through the 003. No deliberate system-sound, surface
or motor test was performed; trigger reproduction and sustained stability
qualification remain pending.

Build 49 is no longer listed. Targeted supported uninstall of the separate
signed build-33 registration succeeded, but macOS retains it as
`terminated waiting to uninstall on reboot`. Its stale Settings entry cannot
be claimed cleared before that cleanup. Supported orphan garbage collection
also queued an unused CH34x serial-driver registration for removal on reboot;
the active Logitech extension was not changed. No reboot, protected-file
deletion or security-policy change was performed. Only build 50 was awaiting
approval and is now enabled.

Deployment record: `build/digi003-deployment50/deployment.json`. Session
evidence: `digi003-build50.log`, `digi003-build50-tests.log`,
`build50-activation-ring-20261030.txt`, and
`build50-playback-ring-20261030.txt`.
