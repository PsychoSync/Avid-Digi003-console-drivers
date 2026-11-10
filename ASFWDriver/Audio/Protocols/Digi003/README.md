# Digi 003: default-off experimental native backend

## macOS Surface Lab

The ASFW app includes a **Digi 003 Surface Lab** page with an eight-strip
surface layout, global indicators, encoder rings, meters, scribble cells and
fader controls. It opens in preview mode. Enabling live output sends only
typed status/feedback commands through selector 1020; clicking a button
indicator does not synthesize a physical button press or invoke a DAW action.
The fader motor path has a separate confirmation and remains disarmed by
default. ASFW reports queue acceptance, not device acknowledgment. Per-control
working/not-working marks are manual owner observations saved locally.

Local input/monitor indicators remain preview-only because the validated typed
command API does not encode their special feedback values. Some main-panel
indicator addresses have only group-level hardware evidence. The Surface Lab
must not be treated as automatic hardware readback or a full Pro Tools control
surface emulator.

### Keeping the console online (Avid keep-alive mechanism)

The 003 shows **Offline** whenever no isochronous stream is running, and ASFW
can deliver console feedback only inside a running 003 stream. On Mac OS X
10.8.5 the console never showed Offline because of how Avid's stack is wired
(statically verified in the MacBook's `Avid00FamilyU` 11.1.1 binary, the same
function addresses as the analyzed 11.2.1 kext, and in the `Avid 003 Family`
CoreMIDI plug-in):

1. The CoreMIDI plug-in's `-[FW003Device initWithDevice:driver:service:]`
   (and `systemWokeUp`) calls `-[FW003Device start]`. That calls
   `IOConnectCallScalarMethod(selector 500)`. It retries every 2 s for up to
   31 tries while the kext answers `kIOReturnNotReady`. It then polls MIDI input
   on a 0.667 ms CFRunLoop timer.
2. Selector 500, `EntryStartMIDI`, calls `CoreStartMIDI`. If an audio engine
   is already running, it only marks MIDI active. Otherwise, it calls engine
   vtable `+0xD00`, `m_audio_003_FWBaseEngine::StartMIDI`.
3. `StartMIDI` requires configured MIDI ports, then calls vtable `+0xC18`
   `StartIsochStreams`. That function keeps a reference count at engine `+0x244`.
   The first reference calls vtable `+0xCD8`, `FW003AudioEngine::StartAudio`,
   which performs the full device start: `(2,0)`, rate, channels, `(1,1)`,
   and the DCL programs. `StopIsochStreams` calls `StopAudio` only when the last
   reference is released.

The kernel therefore streams whenever the MIDI driver is loaded, independent of
any audio client, and CoreAudio clients only add references. ASFW has no
equivalent kernel-held reference yet. The Surface Lab therefore offers **Keep
003 Online**, which is on by default when live output is enabled. It attaches
an output-only, silent CoreAudio IOProc to the ASFW 003 device so the stream
runs. While live output is on, the app does not queue commands when the stream
is not running. It also waits 0.5 s after stream start, because the driver
discards pending surface feedback when a stream starts. A future driver-side
equivalent would be a reference-counted stream start owned by the surface
path, matching `StartIsochStreams`/`StopIsochStreams`.

Armed fader motors follow the mouse while dragging, at up to 50 updates per
second per fader. Only changed positions are sent, and the final position is
sent on release. This replaces the earlier send-on-release behavior and matches
the 1:1 tracking observed with Pro Tools.

### Reading physical fader positions

No recovered message asks the 003 for its current fader positions; the
recovered native protocol contains no position query or dump request. The
console reports a fader only when it is touched (`90 03 tt`) or
moved (`B0 cc vv`).

While the page is visible, the Surface Lab follows the driver's read-only
console capture ring (selector 1018) on a background thread and decodes those
messages. This sends nothing to the 003. Input arrives only while the 003
stream runs, so "Keep 003 Online" or audio playback is needed.

- Faders start as unknown: the cap is dimmed and the readout shows `----`.
- Touching or nudging a physical fader once reports its real position, and
  the on-screen fader then mirrors it. A touched fader gets an orange outline.
- By default, armed motors do not move a fader whose position is still
  unknown. The "Move motors only after a fader reports its position" checkbox
  controls this.
- On-screen dragging is relative: the cap moves from where it is and never
  jumps to the click point. Reported positions are ignored while the mouse
  holds that fader, so motor echoes cannot fight the drag.

For a control-by-control behavior reference from Avid's *003 Family User
Guide*, see the [console behavior map](CONSOLE_BEHAVIOR_MAP.md).

For the 2026-10-31 Sequoia findings and cross-boot continuation plan, read the
[Tahoe handoff](TAHOE_HANDOFF_2026-10-31.md).

This backend is **not hardware-qualified**. Standard builds recognize the captured
**003 console** as `RecognizedUnsupported`, with no selected family, profile or
protocol implementation. `NoAutomaticTraffic` blocks FCP and probe bootstrap;
no automatic register access, channel reservation or stream start is added.
An explicit, default-OFF build option now connects the production surfaces for
local hardware experiments; see [Production wiring](#production-wiring) below.
The existing Avid Mbox Pro DICE implementation is unchanged.

**Candidate 49, staged only:** the optional
`ASFW_DIGI003_AVID_LIFECYCLE=1` build uses authenticated Avid Mac
command/status startup and pre-/post-host-stop handshakes. Both the new flag
and production selection remain default-off. See the
[audio lifecycle comparison](AUDIO_LIFECYCLE_RESEARCH.md) for exact differences,
failure handling, build instructions and remaining RX/TX scheduling gaps.
This candidate does not change PCM, DOT, packet cadence or zero-DBC acceptance;
installed/active build 48 is preserved. Hardware qualification is pending.

**Private test checkout licensing exception:** the local owner explicitly
authorized importing GPL DOT code and lookup tables for private testing.
The playback transform/codec, ordered TX producer, host-session/protocol composition
and their tests are GPL-2.0-or-later, not
Apache-2.0. See [NOTICE](../../../../NOTICE) and
[GPL text](../../../../LICENSES/GPL-2.0-or-later.txt). This does not grant an
Apache-compatible exception or permission to distribute a combined work under
Apache alone. The local production composition now includes the GPL playback
headers even though automatic device selection is disabled by default.

## Build 51: Tahoe pops and cuts (experimental, 2026-11-01)

Evidence comes from build 50's driver log ring on Tahoe 26.6.2 at 44.1 kHz,
playing from Cog.

**Pops.**
- There were 688 `[Digi003Handoff] HAL discontinuity` records, all forward
  gaps of about 370 frames with overlap 0. Each record is a WriteEnd of only
  142 frames whose start is 370 frames past the last written frame.
- They recur every 225,792 frames (5.12 s).
- 225,792 is LCM(512, 882): Cog runs an 882-frame IO buffer on a 512-frame
  device (coreaudiod reports `io_buffer_size 882`,
  `smallest_buffer_frame_size 512`). 882 − 512 = 370.
- The gaps are not at the 12,288-frame ring wrap.
- The handoff queue zero-filled the 370 frames, giving 8.4 ms of silence
  every 5.12 s.

**Cuts.**
- Every `[DigiRxReject] reason=digi-dbc` record observed DBC **0** against a
  random expected value, with a full, contiguous payload. The 003 restarts
  its counter mid-stream.
- Build 50 treated this as a timing loss: RuntimeFault reason 4, then
  RestartRequested, about every 3.5–5 minutes.
- Avid's RX callback rebases the expected DBC to the observed one and keeps
  streaming.
- The one `packet-status` (8) reset happened during StopIO teardown and is
  not a cause.

**TX was healthy.** All 3,229 `[TxPrep]` records report forcedNoData=0,
missedFinality=0 and late1500=0. TX cadence is therefore unchanged; the Avid
blocking cadence remains untested.

Changes, each on only when `ASFW_ENABLE_DIGI003_EXPERIMENTAL=1`:

| Switch (default 1) | Change | Targets |
|---|---|---|
| `ASFW_DIGI003_TX_GAP_RECOVERY` | `Digi003PlaybackQueue::SetGapRecovery`. A forward HAL gap is copied from the HAL output ring when both edges join smoothly: jump ≤ max(0.02, 8 × local slope). Otherwise the gap fades out from the last frame over 64 frames, and the next write fades in over 32. The log now shows `repair=ring\|fade\|zero` with edge metrics and counters. | Periodic clicks |
| `ASFW_DIGI003_RX_DBC_REBASE` | A DBC mismatch on a correctly sized packet is accepted. The expected DBC is rebased, PCM is published, and no epoch reset, timing loss or restart occurs. It logs `[DigiRxRebase] dbc=expected/observed count=N`, rate-limited. Oversized packets still reset. | Cuts and restarts |

**Hypothesis risk.** If CoreAudio never writes the skipped 370 frames, the
ring holds audio from one ring lap earlier (0.28 s). The edge test should then
reject it and fade instead. If `repair=ring` is heard as a smeared or echoed
blip, rebuild with `ASFW_DIGI003_TX_GAP_RECOVERY` set to 0 in the policy
header.

**Workaround test that needs no driver change.** Play the same track from an
app whose buffer divides 512, such as Music. If the 5.12 s clicks vanish, the
LCM diagnosis is confirmed.

**What to check on hardware** with the selector-1011 ring reader:
- `repair=` counts and edge values in `[Digi003Handoff]`.
- That `[DigiRxRebase]` appears where `digi-dbc` resets used to.
- That there is no `RuntimeFault reason=4` / `RestartRequested` during
  playback.

**Rollback:** `build/digi003-deployment50/Installed-before-build50.app` for
build 49, or `build/digi003-candidate50/ASFW.app` for build 50.

**First hardware run (2026-11-01, Cog, about 14 min, watchdog polling every
20 s):**
- The 003 restarted its DBC 3 times (231/0, 244/0, 250/0). Each became a
  `[DigiRxRebase]`, with no StopIO, timing loss or restart. Build 50 would
  have cut 3 times.
- There was 1 HAL gap (514 frames), recovered from the ring with
  `repair=ring`. Edge jumps were 44e-6 and 42e-6 against a threshold of 0.02.
- The periodic 370-frame gaps did not recur in this session.
- TX reported forcedNoData and missedFinality of 0. coreaudiod logged no
  overloads.

### Build 52: follow received device cadence (2026-11-03)

Experimental candidate only, staged at `build/digi003-candidate52/ASFW.app`.
It has **not** been installed or hardware-qualified. Build 51 remains installed;
the signed build-51 candidate is the rollback.

`ASFW_DIGI003_TX_RX_CADENCE` defaults to 1 but only acts when
`ASFW_ENABLE_DIGI003_EXPERIMENTAL=1`. Set the former to 0 to retain nominal
TX cadence. No fixed ppm correction, resampler, larger audio FIFO, extra
packet lead or lower latency declaration is introduced.

The behavioral reference is Linux `digi00x-stream.c:384`, which enables
on-the-fly sequence replay, and `amdtp-stream.c:506-558`, which caches and
replays received data-block counts. `amdtp-dot.c:393` selects non-blocking,
SYT-unaware framing. Public upstream files were retrieved read-only on
2026-11-03; no reference code was copied.

The immutable startup prefill remains nominal. During steady preparation,
`Digi003ReplayCadence` starts 256 accepted RX entries behind the producer using
the existing bounded `rxSequenceReplay` history. Each TX packet follows one
received frame count, including zero-block NO-DATA, without copying RX DBC,
SYT or the RX absolute frame origin. TX DBC advances by its own actual outgoing
blocks; the audio cursor and DOT encoder advance only after successful
publication. A selected count stays reserved across host-frame and slot-acquire
retries, so retries cannot consume another receive entry or discard PCM.

The maximum accepted count is ceil(rate / 8000) + 1 (7 frames at 1x, 13 at
2x). Both encoding scratch space and the actual DMA slot stride reserve this
bound. It is a packet payload capacity change, not extra audio buffering.
Larger observed counts fail explicitly rather than overflowing or truncating.

An unestablished or temporarily ahead-of-RX reader uses nominal cadence.
Epoch changes and overwritten history re-anchor the reader without resetting
the outgoing audio/DBC/DOT timeline. This fallback is observable through
`nominal`, `anchors`, `cursor` and `state` in the coarse `[DigiTxClock]`
heartbeat, alongside actual TX `packet`, `frame`, queue `written`, and
host-wait counts. The prefill is not included in the replay/nominal counters.
Persistent nominal fallback is not successful clock following. Missing RX
entries or re-anchoring can leave a bounded phase discrepancy; this candidate
does not reconstruct unobserved samples or prove recovery from sustained RX
loss.

Expected FIFO-empty polling in the production path now emits at most one
`[DigiTxWait]` diagnostic per second rather than flooding the retained ring.
Fatal TX rejection also reports the actual frame and queued write end.
Host starvation inside the must-commit window remains fatal: this experiment
targets the measured accumulating demand mismatch, not arbitrary host stalls.
Build-51 HAL gap recovery and RX DBC rebase remain enabled. The approximately
211-ms output safety offset at 48 kHz is unchanged.

Validation:

- The two-hour 48-kHz/-67-ppm simulation processes **57,600,000 cycles**;
  receive-to-transmit frame lead varies by at most **one frame**. Fixed-six
  demand would exceed the received frame supply by more than 23,000 frames.
- Variable-count tests at all four rates compare payloads against a continuous
  DOT oracle and check actual byte counts, DBC, absolute TX frame advancement,
  NO-DATA, buffer canaries, invalid counts and retries.
- The real driver preparation/emulated transport fixture sends 5-, 6- and
  7-frame packets and NO-DATA through immutable slots, without late writes.
  Bootstrap, receive starvation, epoch changes and history overwrite are
  covered separately.
- Focused opt-in regression selection: 83 passed, two policy-inapplicable
  RX tests skipped. Standard experimental-off selection: 57 passed, two
  replay-specific tests skipped.
- The existing five-second
  `Digi003Handoff.ConcurrentTimelineGapsKeepOwnershipAcrossRepeatedWraps`
  timeout reproduces in the untouched pre-change binary too. It is excluded
  from those passing selections and is not claimed fixed.
- Debug DriverKit builds succeeded for x86_64 and arm64e. Existing analyzer
  findings in SCSI, post-reset timing and AV/C lifecycle are unrelated to
  this change. The staged app/dext pass strict deep ad-hoc signature checks
  with entitlements identical to the working build 51.

Hardware qualification still requires installing/activating the candidate and
playing longer than the previous failure interval while verifying stable TX
lead, sustained replay counts, limited nominal fallback and no audible cuts.
Unit tests and signatures are not proof of device acceptance or audible
stability. Session build/test logs use the `digi003-clock52-` prefix in `build/`.

**Approved deployment (same evening).** Build 52 was subsequently installed
and activated through the app's normal system-extension workflow, with owner
approval and no reboot. Running PID 7912's registered dext reports version 52,
passes strict signature verification, and matches candidate SHA-256
`9e16c4f06424127934c87f41d7aa2de73fe8acad7e06381741a24eda96154983`.
The 003 is the default 48-kHz input/output/system output, 18 channels each way.
Initial live `[DigiTxClock]` samples show sustained replay (319,568 packets),
zero nominal fallback, one anchor, `state=none` and zero host waits.
TX lead is about 1,000 packets (historical minimum 997). This verifies initial
clock-following operation, not long-run stability or audible quality.
The installed build-51 app was preserved at
`build/digi003-deployment52/Installed-before-build52.app`; deployment identity
and initial counters are recorded in that directory's `deployment.json`.

**First long playback qualification (inspected 2026-11-04).** The owner reports
music played successfully with no audible cuts. Read-only inspection found the
same build-52 process (PID 7912) and matching binary hash still active.
Selector 1011 retained all 8,841 records from startup (oldest sequence 1), so
this run's coarse heartbeats and lifecycle boundaries were not overwritten.
The longest continuous StartIO-to-StopIO interval was **6,474.21 seconds**
(1 h 47 min 54 s), approximately 22:19 to 00:07 local. Subsequent short
sessions also occurred; the longest session is the qualification run, not the
very last brief StartIO interval.

| Recorded check during the long run | Result |
| --- | --- |
| TX packets at normal StopIO | 51,791,328 |
| TX underruns / forced NO-DATA / missed finality | 0 / 0 / 0 |
| Steady sampled committed margin | 998-1,008 packets; cumulative minimum 993 |
| Hardware ring / must-commit threshold | 504 / 512 packets; minimum remained 481 packets above the must-commit threshold |
| Maximum preparation latency / >=1,500 us wakes | 596 us / 0 |
| RX replay at final heartbeat | 51,768,448 packets; nominal fallback 0, one anchor, `state=none` |
| Host-frame waits / TX fatal / runtime restart during playback | 0 / 0 / 0 |
| Normal StopIO callbacks / WriteEnd calls | 713,780 / 713,780 |
| Tolerated DBC rebases | 25 |
| HAL timeline gaps | 6: five ring recoveries and one fade |
| CoreAudio overload events during the interval | 6 |

At the last heartbeat, TX packet 51,769,960 mapped to audio frame 310,598,815:
**20,945 fewer frames** than fixed-six demand, while committed lead remained
stable. This is direct live evidence that the new cadence removes the
accumulating demand excess seen with build 51 over a substantially longer run.
It does not prove the behavior under every clock, rate or receive-loss condition.

The overloads and repaired HAL gaps mean this was **not anomaly-free timing**.
The driver tolerated them without recorded starvation or restart, consistent
with the owner's listening report. One later short session logged a
`packet-status` replay reset and queued/declined RuntimeFault approximately
1 ms **after** StopIO/device-quiesce began; its stale restart was dropped.
That teardown event is not a fault during the long music session. The unified
log also retains the two earlier build-51 TX fatals; neither belongs to build 52.

Evidence: session files `build52-last-usage-20261104-{ring.txt,system.txt,analysis.json}`
and `analyze-build52-usage.py`. There was no continuous packet-by-packet watchdog
for this run, no independent bus trace and no new acoustic/latency measurement.
This qualifies one long 48-kHz playback run, not full protocol/spec compliance,
all four sample rates, capture/duplex, DAW integration or the unchanged
approximately 211-ms safety latency. No driver reset or configuration change
was made for the inspection.

## Captured identity

### Build 51 long-playback stop (2026-11-03)

Read-only inspection after the owner reported an abrupt stop found build 51
still running (PID 96014) and the 003 still published as the default 48 kHz
input/output. No restart, reactivation or device reset was performed.

The captured ring shows a TX starvation fault around 20:26 local:

- Packet 19,638,199 was rejected with `PacketProduceError::HostFramesNotReady`
  (12), then `TxProducerFatal` reported `runtimeReason=7` (`TxSlotInvariant`).
- The packet was inside the must-commit window. The existing Digi003 branch
  treats missing host frames there as fatal, clears TX RUN, and leaves HAL IO
  callbacks returning `0xe00002c2`. The device has not disappeared.
- The minimum committed lead fell from 527 to 511 packets over 28.50 seconds,
  even though `late1500=0`, `forcedNoData=0`, and `missedFinality=0`.
- Across nine retained RX timestamp records, 1,536,000 frames spanned 256,017
  bus cycles. Fixed six-frame TX would consume 1,536,102 frames over those
  cycles: 102 more frames, approximately 66 ppm. This is evidence for RX/TX
  cadence mismatch gradually exhausting the playback lead, not merely a
  host-clock-vs-bus-clock rate discrepancy.
- Repeated FIFO `Empty` (`failure=3`) retry logging consumed almost the entire
  retained ring; the beginning of starvation was already overwritten.

The immediate failure path is established. A future fix must reconcile outgoing
frame demand with the receive/device clock and define bounded starvation
recovery. Merely increasing the safety buffer postpones a drift failure and
worsens latency. Suppress/rate-limit expected-empty retry logs while preserving
a first-fault snapshot. No corrective driver was built or installed for this
inspection.

**Follow-up: distinguishing cadence from dropped packets (same evening).**
Selector 1018 retained the final 4,096 accepted packets after TX stopped.
A read-only export found one unchanged stream token/binding/epoch at 48 kHz:

| Check | Result |
| --- | --- |
| Packet frame counts | 4,088 packets of 6 frames, 5 of 5 frames, 3 of 7 frames |
| Capture sequence gaps / contention drops | 0 / 0 |
| Receive timestamp cycle gaps | 0; all 4,095 adjacent intervals advance exactly one cycle |
| DMA descriptor index gaps | 0; every descriptor advances by one modulo 504 |
| DBC continuity errors | 0; each next DBC equals previous DBC + previous packet's actual frame count modulo 256 |
| Absolute sample-frame cursor gaps | 0 |
| Frames between first/last packet starts | 24,568, versus 24,570 at fixed six-frame cadence |

This directly demonstrates device-side variable packet cadence in the observed
window, rather than a missing packet being mistaken for a slower sample clock.
The 5- and 7-frame packets retain the expected cycle and DBC progression. Their
net two-frame deficit is about 81 ppm over this short 0.512-second sample.
The earlier 32-second ZTS window averages about 66 ppm below six frames per
cycle (102 fewer frames), consistent in direction and scale. Do not treat
either short-window estimate as a calibrated oscillator measurement.

The fixed six-frame TX cadence therefore has evidence of consuming audio faster
than the received device-clock timeline supplies it. That is consistent with
the shrinking TX lead and eventual host-frame starvation. The retained window
cannot rule out separate packet loss earlier in the session, and accepted
metadata is not an independent hardware bus-analyzer trace. The exact device
oscillator/firmware mechanism remains unproven; there is no justification for
inventing a fixed 66-ppm correction. Follow actual receive cadence/clock instead,
with packet-size bounds and coherent DBC/DOT state, and test long-run lead
stability before deployment.

Session evidence: `build51-retained-rx-clock-20261103.csv`,
`build51-rx-clock-analysis-20261103.json`, and
`read-003-retained-clock.cpp`. No restart, stream start, feedback command or
driver installation was performed to obtain this evidence.

**20-minute recovery/watch trial (2026-11-03).** The owner approved normal
app deactivation/reactivation of build 51; the old faulted process exited and
the new process (PID 42438) published the 003 at 48 kHz. No forced removal,
reinstall or reboot was needed. Two read-only watchdogs then completed:

- 120 ten-second windows, about 9.6 million received packets, no capture
  sequence gaps or frame-cursor gaps.
- 116 windows had no cycle/DBC anomalies. Across 1,160.0175 seconds of those
  clean cycle intervals, the measured cadence was **-67.0608 ppm** relative
  to six frames per FireWire cycle (47,996.7811 frames per nominal 8,000
  cycles). This is a relative bus-cadence measurement, not an absolute
  calibrated sample-clock frequency.
- The remaining four windows contained two receive-cycle anomalies and four
  DBC anomalies. The corresponding four `[DigiRxRebase]` events were tolerated;
  no replay reset, TX fatal fault or restart request appeared. The aggregate
  watchdog does not retain the exact cycle deltas, so these two anomalies
  cannot yet be classified as missing, duplicated or misdated cycles.
- Crucially, TX committed lead stayed near **1,000 packets** throughout this
  run; its historical minimum moved from 997 to 983, not a steady half-packet
  per second decline. The measured cadence difference therefore does **not**
  by itself establish the cause of the earlier lead collapse. RX-derived HAL
  timing, host writes and TX scheduling must be correlated before applying
  a correction.

No ppm correction was applied. Approximately -67 ppm is a reproducible
measurement in this run, not yet a justified transmitter tuning constant.
Next capture should retain exact anomalous cycle deltas and correlate host
write end, TX audio-frame cursor and committed lead over a full long-playback
failure. Session evidence: `build51-clock-watch-20261103.csv`,
`build51-clock-watch-20261103-ring.txt` and
`build51-clock-watch-20261103-summary.json`.

**Second stop captured with correlated watchdogs (same evening).** The next
read-only observation caught another failure about 940.5 seconds after its
one-second telemetry collector began, around 21:56 local. The driver remained
PID 42438; no reset, reactivation or timing change was made.

- TX again rejected `HostFramesNotReady` (12), this time at packet 18,590,910,
  then reported `TxSlotInvariant` (7) and cleared IT RUN. Committed lead at
  the fatal boundary was 510 packets, below the 512-packet must-commit
  threshold (504 hardware packets plus one 8-packet group).
- Unlike the earlier short trial, this capture shows sustained lead erosion.
  Thirty-second median current margins sampled every two minutes were about
  1,000, 1,000, 921, 844, 800, 732, 668 and 598 packets. The historical minimum
  fell from 983 to 510. After the first two minutes its fitted decline was
  **0.5405 packets/s**, equivalent to about **3.243 frames/s** at six frames
  per packet.
- Clean receive windows measured **-67.126 ppm**, equivalent to about
  **3.222 fewer frames per nominal bus-second** than fixed six-frame TX.
  Independently, 235 RX timestamp records span 7,487,994 bus cycles and
  44,924,928 frames: a 3,036-frame deficit versus fixed-six demand.
  The scale agrees closely with the measured lead erosion. Together these
  observations substantially strengthen cadence mismatch as the explanation;
  the earlier flat lead alone was not sufficient to dismiss it.
- The log retained 190 host write-end samples through the run, with no
  multi-second sampling gap beyond the normal five-second log interval.
  They continued advancing to 0.639 seconds before the fatal. They are
  sampled publication cursors, not a trace of every HAL callback; a final
  short callback stall cannot be excluded. Fixed-six TX demand at the rejected
  packet is inferred as frame 111,545,460 from the configured zero packet/frame
  origin and the producer's advancement, not read from a live exported frame
  cursor.
- Exact receive metadata captured four DBC resets. One also advances both
  the receive timestamp and descriptor index by two (281 to 283), with
  consecutive capture sequences. That is a skipped receive cycle/descriptor
  in accepted metadata, not a reader sequence loss; an independent bus trace
  would be needed to establish where it was lost. This occurred about
  **593 seconds before** the fatal. The last DBC anomaly was about **567
  seconds before** it. No receive cycle, DBC, capture-sequence or frame-cursor
  anomaly was recorded in the intervening final minutes.
- The retained final 4,096 packets also have continuous sequence, cycle,
  descriptor, DBC and frame cursors, with zero reported capture contention.
  Receiver counters showed no short packets, bad CIP headers, zero DBS or
  geometry mismatches. RX continued briefly after TX stopped, then its
  counters froze. Interrupt-stall watchdog messages first appear **after**
  the TX fatal, so those messages do not establish an interrupt stall as
  the initiating cause.

The watchdogs were stopped after preserving the fault and retained metadata,
rather than collecting hours of unchanged fault state. Session evidence:
`build51-long-watch-20261103-{clock.csv,health.csv,anomalies.txt,ring.txt}`,
`build51-second-drop-20261103-{ring.txt,retained.csv,analysis.json}`, and
`analyze-003-second-drop.py`.

The next experimental correction should make TX frame demand follow the
observed receive/device timeline with bounded buffering and coherent
DBC/DOT advancement, plus bounded starvation recovery and rate-limited empty
retry diagnostics. A fixed approximately 67-ppm adjustment remains a
testable approximation, not an installed or validated fix. Do not confuse
relative bus cadence with calibrated host-wall-time sample frequency.

### Frequent playback cutouts: DMA completion ownership (build 45)

The build-44 driver ring preserved during the 2026-10-22 evening investigation
contains 37 `DigiRxReject reason=digi-dbc` events, all with an observed DBC of
zero and a nonzero expected counter. Each triggers receive-timing recovery and
a duplex/CoreAudio restart. The first and last events span roughly 151 minutes;
the average interval is about 4.2 minutes. Inspected stop summaries report zero
TX underruns, critical gaps and descriptor exhaustion. This establishes the
restart trigger, not whether the device actually transmitted malformed packets.

`IsochRxDmaRing::DrainCompleted` had treated either a nonzero transfer status
**or a changed residual count** as completion. In packet-per-buffer mode, a
residual-only update does not establish that OHCI has finished writing the
packet. The old path could publish partial/stale payload and rearm a descriptor
still owned by hardware. Linux's `handle_ir_packet_per_buffer` in
`drivers/firewire/ohci.c` instead waits for nonzero transfer status.

Build 45 snapshots the descriptor status word and requires nonzero transfer
status before reading the payload, delivering it or rearming the descriptor.
It retains ordered draining, completed error delivery and all Digi packet-size,
geometry, DBC and receive-cycle continuity checks; it does not ignore zero DBC.
Regressions reproduce premature publication/rearm before the fix, then verify
that residual-only descriptors (including zero residual) block later packets,
completed short/full packets are delivered, and errors/ring wrap remain visible.
All 46 receive-context tests and 67 conversion/playback/DOT tests pass.
The experimental driver builds for x86_64 and arm64e. The signed build-45 app
was copied to `/Applications/ASFW.app` after owner approval, with the prior app
backed up in the deployment's `Build45/Installed-before-build45.app`. App and
embedded driver both report bundle version 45, and deep/strict signature
verification passes. The owner will activate it and reboot; no activation or
reboot was requested by the assistant. Verify the running server after reboot
against the installed driver SHA-256
`440496f5861621389529a591625dd8c028330a8be9c788c7076fcf7da45cba72`.
Sustained audible playback is still required to establish whether this fixes
the cutouts.

The separate loud-passage distortion report was also reproducible through the
iMac headphone output with the same material. No gain reduction or sample
conversion change was made: exact full-scale saturation tests pass, and the
Digi producer already replaces NaN samples with zero before conversion.

**Post-reboot result:** the attached server reports version 45 and its binary
SHA-256 matches the installed build above. Nevertheless, the subsequent ring
contains five more `digi-dbc` rejections with observed DBC zero, at driver times
573.980, 828.882, 1000.755, 1274.281 and 1338.192 seconds. These again caused
stream restarts; inspected stop summaries show zero TX underruns. Some occurred
before automated encoder probing. Thus the DMA completion fix alone did not
resolve the cutouts; the origin of zero-DBC data packets remains unestablished.

Build 46 adds bounded `[DigiRxWire]` diagnostics alongside existing rejected
packet logs: both raw receive-prefix quadlets (little-endian interpretation),
isochronous header data length, DMA-derived data length, transfer status,
residual count, first MIDI/PCM words and final payload word. These distinguish
a real zero-DBC payload from a header-only packet with stale DMA tail without
changing acceptance, continuity checks or recovery. A regression deliberately
provides disagreeing wire/DMA lengths and verifies that both are logged, PCM
is not published and the existing DBC reset still occurs. All 47 receive-context
tests pass and both DriverKit architectures build. Hardware evidence from this
diagnostic build remains pending; no zero-DBC-ignore workaround was added.
After owner approval, the signed app and embedded driver (both version 46)
were installed at `/Applications/ASFW.app`; activation and reboot are left to
the owner. The prior installed app is preserved in the deployment's
`Build46/Installed-before-build46.app`. Deep/strict signature verification
passes. Expected running driver SHA-256 after activation:
`22f27f80c77ca5fa89d48ea30c6daa1e5eac35e4fcdfe5b609257a51394ee07a`.

### Build 40 long-idle check (2026-10-22)

An independent audible dropout later at 14:24:07 was a real receive-path fault:
`DigiRxReject reason=digi-dbc bytes=16 dbc=233/0 cip=000b0000:90040000`.
This packet contains the receive prefix and CIP header but no sample blocks.
The production consumer incorrectly checked its DBC against the next expected
audio-data DBC, triggering a CoreAudio restart; the hardware clock and duplex
transport were ready again about 471 ms later. Bus generation remained 6 and TX
reported no underruns. This is distinct from the normal stopped/idle indication.

Build 41 excludes header-only packets from the pre-publication DBC check,
matching `Digi003HostSession`. Such packets neither advance PCM nor replace the
expected DBC; subsequent data must still be continuous. Packet/header/geometry
validation and real data-gap failures remain enforced. Regression tests cover
header-only packets between continuous data at all four rates, and all 40
receive-context tests pass. The driver builds for x86_64 and arm64e. Build 41
has not been installed or hardware-qualified; the running driver remains 40.

After the owner's audible 48-to-96 kHz trial, the preserved driver ring shows a
successful CoreAudio stop into `state=idle`, not an active-stream failure. The
device remained discovered in bus generation 6 throughout the roughly six-hour
idle period. A subsequent five-second silence-only HAL IOProc probe at 96 kHz
restarted successfully: 985 callbacks of 512 frames, median interval 5333.1 us,
zero reported TX underruns, and a clean stop. No driver reload, bus reset or
reboot was needed. This verifies restart after idle, not six hours of continuous
96 kHz playback or audible output from that probe.

The Audio Geometry cadence display must distinguish stopped transport from a
stalled active stream: idle cursors normally do not advance. The source UI now
shows neutral `idle` while `isStreaming` is false; a zero observed packet rate
while streaming remains a red `stalled` indication.

### Read-only system and MIDI audit

Run from the checkout root:

```sh
swift tools/digi003-system-audit.swift > /tmp/digi003-system-audit.json
swift tools/digi003-system-audit.swift --self-test
```

The JSON lists PCI devices with Thunderbolt ancestry paths, FireWire controller
class codes, ASFW/Thunderbolt services, and CoreMIDI sources and destinations.
`--probe-user-client` additionally opens/closes the ASFW type-0 user client
without sending selectors. Access may require the existing application's
entitlements; failure is reported rather than treated as missing hardware.
No driver loading, hardware writes, MIDI traffic or stream changes are performed.
Exit status is 1 for incomplete inventory/cleanup errors, 2 for invalid arguments;
absent hardware/endpoints and a denied access probe are reported findings.

On Tahoe the intended control bridge is:
Thunderbolt/PCIe FireWire controller -> existing ASFW DriverKit transport ->
bounded console MIDI-slot handoff through a dedicated user-client interface ->
user-space bridge -> CoreMIDI -> Logic Pro. The reverse direction carries
feedback only after the console protocol is verified. This does not depend on
IOFireWireFamily or a native kernel FireWire driver. Controller visibility,
user-client access, console discovery, and usable MIDI endpoints are separate
milestones. The backend now has a raw, read-only slot capture seam described
below, not a decoded CoreMIDI handoff or verified console protocol translation.
The audit does not claim either.

### Raw reserved-slot capture (build 42)

Local validation: all 44 receive/capture tests pass, including slot isolation
at every rate, non-destructive paging, capacity overwrite reporting, concurrent
readers and preserved PCM/generic-MIDI behavior. The three queue/slot tests
also pass 20 repeated runs. The capture driver builds for x86_64 and arm64e;
the signed recorder rejects selector 1018 on the older active driver rather
than pretending it captured anything.

Build 42 is installed and its capture selector is active after reboot. A fresh host-app build was blocked by unresolved
Swift package modules `DequeModule` and `Atomics`, including through the app
scheme. The staged build-42 package therefore uses the known-working build-40
host executable with the new driver and refreshed bundle version/signatures.
The idle-label UI correction remains source-only. Physical touch-only captures
now establish the receive patterns below; no console transmit mapping is enabled.

The primary Digi receive consumer copies **only slot zero** from each accepted
data block, after packet validation. PCM slots still go exclusively to the
capture codec, and generic MPX-MIDI decoding is not used. The tap issues no
device transactions and does not initialize, drive motors, or change console
mode. It observes the existing experimental Digi stream; no stream means no
samples. Isolated fader-touch trials demonstrate control traffic in this mode;
other control encodings remain unverified.

Storage is fixed: 4,096 records of 128 bytes (512 KiB plus ring bookkeeping).
Each record holds all slot-zero words for one packet, including repeated/idle
words, in original sample-block order, up to 8 frames at 1x or 16 at 2x.
The producer never waits, allocates, formats or logs. A nonblocking gate protects
record copies against readers; contention drops are counted. Old records are
overwritten at capacity. At 8,000 packets/s retention is approximately 512 ms.
Selector **1018** provides non-destructive cursor pages (24 records, 3,120 bytes)
to entitled user clients. It takes a version-1 `ConsoleCaptureRequest`; reserved
fields must be zero. It returns `kIOReturnBusy` rather than waiting. Readers
detect missing sequences and inspect cumulative contention drops; no decoding
or complete-capture claim is valid across an unaccounted gap.

Build the recorder from the checkout root:

```sh
xcrun clang++ -std=c++23 -Wall -Wextra -Werror -O2 \
  tools/digi003-console-capture.cpp -framework IOKit -framework CoreFoundation \
  -o build/digi003-console-capture
codesign --force --sign - \
  --entitlements tools/digi003-console-capture.entitlements \
  build/digi003-console-capture
build/digi003-console-capture --status
```

An older driver rejects selector 1018; an empty successful status is **not**
evidence that controls work. The recorder does not start audio or reload drivers.
With capture-enabled build 42 active and an audio stream already running:

```sh
# Do not touch any console controls during the baseline.
build/digi003-console-capture --label baseline --seconds 10 > build/003-baseline.jsonl
# Run these separately, manipulating only the named control in each window.
build/digi003-console-capture --label fader1-touch --seconds 10 > build/003-fader1-touch.jsonl
build/digi003-console-capture --label fader1-move --seconds 10 > build/003-fader1-move.jsonl
build/digi003-console-capture --label encoder1-cw --seconds 10 > build/003-encoder1-cw.jsonl
```

Wait for the stderr capture prompt before acting. For touch, touch/release
without moving the fader; for movement, sweep slowly up and down; capture encoder
counterclockwise separately, then individual mute/solo/select press-release and
transport buttons. Keep the same rate and connection and retain the baseline.
If any recorder exits nonzero or reports `loss`, repeat that window before
inferring a mapping. Durations are bounded to 1..60 seconds.

JSONL contains `start`, `console_slot`, `loss` and `end` events. Slot records
include sequence, opaque stream-instance token (not a GUID or address), binding
generation, hardware timeline epoch, sample-frame cursor, batch host ticks and
cycle timer, descriptor, receive timestamp, nominal rate, DBC, frame count, and
`words`: eight-hex-digit numeric big-endian wire values, one per sample block.
No PCM samples are exported. `start` supplies the mach timebase ratio. Batch
host ticks are a drain observation, **not** a per-control event timestamp; the
receive timestamp/cycle timer provide the packet-time correlation.

`loss` reports overwritten records or producer contention. `end` summarizes
record and loss counts; absent streaming, output failure, query failure and
loss return a nonzero exit code. Stream tokens/epochs/generations must be
separated during analysis; a restart must not be treated as a control gesture.

#### Physical touch evidence (2026-10-22, interactive trials)

The user confirmed isolated touch/release with no movement or other controls.
Files below are local JSONL recordings under `build/`, not committed fixtures.
All five windows recorded zero overwrite loss, zero contention drops and zero
data-packet DBC gaps at 96 kHz:

| File | Packets | Non-idle words | Stream token / binding / epoch |
| --- | ---: | ---: | --- |
| `003-baseline-interactive-1530.jsonl` | 39,990 | 0 | 10 / 3 / 1 |
| `003-fader1-touch-interactive-1530.jsonl` | 159,993 | 30 | 10 / 3 / 1 |
| `003-fader2-touch-interactive-1530.jsonl` | 119,989 | 32 | 10 / 3 / 1 |
| `003-fader1-hold-interactive-1530.jsonl` | 63,989 | 2 | 11 / 3 / 1 |
| `003-fader1-release-interactive-1530.jsonl` | 63,990 | 2 | 11 / 3 / 1 |

The baseline contained only `80000000`. Each observed event comprises
`809003e2` followed by one of these raw words:

| Physical control | Touch-associated word | Release-associated word |
| --- | --- | --- |
| Fader 1 | `804000e1` | `800000e1` |
| Fader 2 | `804100e1` | `800100e1` |

Fader 1 produced eight `804000e1` and seven `800000e1` events in the repeated
trial; fader 2 produced eight of each corresponding word. Separate fader-1
hold and release windows each captured exactly one pair, respectively
`809003e2 -> 804000e1` and `809003e2 -> 800000e1`. The user confirmed the
hold/release sequence but noted difficulty timing actions against chat prompts.
Do not use window endpoints alone to infer the physical touch state.

This supports a channel index of 0/1 in the second word and a touch-state
difference of `0x00400000` for these two faders only. Do not extrapolate all
channels or declare the fragments decoded MIDI yet. One fader-2 pair spans
eight sample frames, with idle words between fragments; parsing must preserve
order across idle words and packet boundaries rather than require adjacency.
The stream token changed between the repeated trials and the hold/release
trials; each individual recording has a single stream identity and is analyzed
separately. Earlier `003-fader1-touch-1525.jsonl` remains gesture-unconfirmed.

#### Fader movement and decoded framing (2026-10-22, spoken-cue trials)

Spoken `say` cues replaced chat-prompt timing. Both 15-second recordings were
lossless, contention-free and DBC-continuous, with one stream identity each:

| File | Packets | Non-idle words | Messages |
| --- | ---: | ---: | --- |
| `003-fader1-move-voice-1540.jsonl` | 119,989 | 654 | 3 touch, 324 position |
| `003-fader2-move-voice-1540.jsonl` | 119,985 | 652 | 1 touch, 325 position |

Every non-idle word in all six gesture recordings fits this framing, with no
leftover bytes or messages starting on a non-status byte:

- Slot word `0x80 AA BB Ln`, where `L == 0xE` and `n` (1 or 2) is the count of
  valid bytes, taken in order `AA`, then `BB`. `0x80000000` is idle.
- Valid bytes concatenate, across idle words and packet boundaries, into
  three-byte MIDI-like messages.
- **Fader touch:** `90 03 tt`; `tt & 0x40` = touched, `tt & 0x07` = fader index
  (0 = fader 1, 1 = fader 2). Release clears bit 6.
- **Fader position:** `B0 cc vv`; `cc & 0x07` = fader index, and the 10-bit
  position is `(vv << 3) | (cc >> 3)`. Fader 1 swept 3 -> 1023 -> 251, and
  fader 2 swept 0 -> 1023 -> lower. Each sweep has exactly one direction
  reversal and no repeated consecutive values, which is consistent with a smooth
  physical movement. The coarse value alone (`vv`) agrees.

The fader-2 recording ended before its release message, so the window ended
while the user was still touching the fader.

#### Full surface input map (2026-10-22, per-button confirmed trials)

Each later trial named one physical control and its location, waited for the
user to confirm they had found it, then cued "Go" by voice. Labels were checked
against photographs of a 003 top panel. The recordings under
`build/voice-batch-1545/` are lossless and DBC-continuous, and every switch
decodes to exactly one distinct code with no collisions. Mislabelled attempts
were renamed (`select6-actual`, `fader5/7-touch-actual`); unconfirmed ones
are in `unconfirmed/`, and `rec1` is invalid because no such button exists.

**Switches:** `90 rr ss`, with `ss & 0x40` = pressed and `ss & 0x1f` =
column `c` (the binary decoder confirms five bits; captured columns fit four).
Columns 0-7 are channel strips, with row 0 = Select, 1 = Solo,
2 = Mute and 3 = fader touch. Confirmed on strips 1, 3, 4, 5, 6, 7 and 8.

| Column | Row: control |
| --- | --- |
| `0xA` | 0 Pan, 1 Send, 2 Insert (Console View); 3-7 Position A-E; 8 Shift; 9 Opt/Alt; 0xA Ctrl/Win; 0xB Cmd/Ctrl; 0xC Default; 0xD Input; 0xE Write; 0xF Read; 0x10 Touch; 0x11 Off; 0x12 Latch; 0x13 Suspend |
| `0xB` | 0 EQ, 1 Dynamics, 2 Insert, 3 Pan/Send (Channel View); 4 Page left; 5 Page right; 6 Master Bypass; 7 ESC; 8 Display Mode |
| `0xC` | 0 Enter, 1 Undo, 2 Save, 5 Rec Arm, 6 Meter |
| `0xD` | 0 Flip, 1 Mstr Faders, 2 Bank, 3 Nudge, 4 Zoom, 5 Left, 6 Right, 7 Up, 8 Down, 9 Utility, 0xA MIDI Edit, 0xB MIDI Recall, 0xC Fader Mute, 0xD Focus |
| `0xE` | 0 Plug-in, 1 Mix, 2 Edit (Windows); 3 Loop Play, 4 Loop Rec, 5 QuickPunch; 6 RTZ, 7 Rew, 8 FF, 9 Stop, 0xA Play, 0xB Record; 0xC Mem Loc |
| `0xF` | 0 Mic/DI 1, 1 HPF 1, 6 Mic/DI 4 (inferred Mic/DI n = 2(n-1), HPF n = 2(n-1)+1); 0xA monitor Mute, 0xB Mono, 0xC Alt CR, 0xD Aux In, 0xE 3/4->HP2, 0xF Aux In->7/8 |

Opt/Alt's capture also contained an unexplained fader-1 touch and a `B0 00 00`
position; the user may have brushed the fader. The column-F switches act
locally on the analog hardware, and the console reports them as well.

**Continuous controls (`B0 cc vv`):**

- Faders: `cc & 0x07` = strip, 10-bit position `(vv << 3) | (cc >> 3)`
  (strips 1, 2 and 8 swept 0-1023).
- Channel encoders: `B0 40+n vv`, n = strip-1 (strips 1, 4, 8), relative:
  `41` = one step clockwise, `3F` = one step counterclockwise.
- Jog wheel: `B0 4E 41` / `B0 4E 3F`, same relative encoding.
- Shuttle ring: `B0 5E pp`, absolute position 0-15 with center 8.

**Not reported:** analog gain, monitor and headphone knobs, and MIDI Map A/B
(the console handles these locally; display changed and returned). The HPF
2/3/4 and Mic/DI 2/3 switches were not individually captured.

The first outgoing LED probe is verified below. Subsequent binary analysis and
coordinated ring/meter/LCD trials are consolidated in the
[native protocol reference](NATIVE_PROTOCOL.md). A native ownership/initialization
handshake remains unresolved. Live translation remains disabled until a receive decoder and bridge
mapping are implemented and tested against these recordings. The capture tap
is a raw observation seam, not a MIDI endpoint or control-surface
implementation.

#### Console transmit path (versioned transmit API, probe only)

No public source documents the bytes Pro Tools sends to drive motors, LEDs or
the display, and none could be sniffed here (no Pro Tools and no bus
analyzer). Linux `snd-firewire-digi00x` and the installed Avid kext agree on
the **transport**:

- Console output uses slot 0 of the host-to-device stream, the mirror of the
  receive slot. Linux `amdtp-dot.c` `write_midi_messages` tags the console
  port as `0xE0 | n`.
- Avid `FW003DCLOutputProgram::ScheduleMidiPacket` writes
  `(0x80|n) b0 b1 ((streamIndex << 5) | n)`. `kMIDIOutputPortStreamIndex` is
  `{0, 1, 7}`, with port 3 named "Port 3 (Control)" in the kext. It writes at
  most one word into data block 0 of a packet and spaces words for one port
  by about eight packets.

`Digi003ConsoleTransmit.hpp` implements that packet framing for all three
MIDI streams:

- A bounded 512-byte all-or-nothing queue (`ConsoleTransmitQueue::Shared()`).
  The real-time producer never waits: under contention it sends nothing and
  counts a skip. Bytes from different streams are never packed into one word.
- Port 1, Port 2, and Port 3 (Control) use stream indices `0`, `1`, and `7`,
  respectively. Their data-block positions satisfy
  `(dbc + f) % 8 == 0`, `1`, and `2`. `Digi003TxPacketProducer` uses each
  stream's position while preserving the existing one-word-per-eight-packets
  pacing. PCM, DOT state and the CIP header are untouched.
- Each `Digi003ProductionTx::Configure` (stream start or rate change) discards
  queued bytes, so stale motor or LED commands are never replayed.
- Bytes taken for a packet whose publication fails are lost; that failure
  faults the stream anyway.
- User-client selector **1019** accepts version-1 requests unchanged, defaulting
  to Port 3/Control, and version-2 requests selecting stream index `0`, `1`, or
  `7`; both carry up to 48 MIDI bytes and use flag bit 0 to clear first. The
  returned `ConsoleTransmitStatus` is unchanged. An empty request is a status
  query. The sender keeps its default and `--port control` requests on version
  1 for compatibility; `--port 1` and `--port 2` require version-2 driver
  support.
- The driver attaches no meaning to the bytes. The *payload* (which bytes light
  an LED, move a motor or write the LCD) is being established by interactive
  hardware probes.

```sh
xcrun clang++ -std=c++20 -Wall -Wextra -Werror -O2 \
  tools/digi003-console-send.cpp -framework IOKit -framework CoreFoundation \
  -o build/digi003-console-send
codesign --force --sign - \
  --entitlements tools/digi003-console-capture.entitlements \
  build/digi003-console-send
build/digi003-console-send --status
build/digi003-console-send --send "90 00 40"   # verified: Select 1 LED on
build/digi003-console-send --port 1 --send "B0 0E 7F" # MIDI Map A feedback probe
build/digi003-console-send --port 2 --send "90 00 40"
build/digi003-console-send --clear             # drop anything still queued
```

#### Experimental typed surface feedback

The read-only [DSI investigation](DSI_RESEARCH.md) records the next confirmed
hardware/DAL dependency, streaming compatibility stubs and non-003 firmware
paths. It makes no changes to build 47, audio processing or installed software.
The subsequent [platform/DAE investigation](PLATFORM_DAE_RESEARCH.md) identifies
the authenticated 003 DAL backend and a distinct port-seven system-text path.
It remains research-only; existing native feedback packets are unchanged.
The [kernel/settings follow-up](KERNEL_SETTINGS_RESEARCH.md) records the
authenticated macOS 003 transport, control stream 7, packet/audio processing,
and the version mismatch in the supplied Windows DAL driver.
The [user-space bridge follow-up](USERSPACE_BRIDGE_RESEARCH.md) continues
into the CoreMIDI mapped queues, helper/interface and newly supplied Windows
components. It is research-only, not an activated driver update.
The [Console/ASIO and x86 AFnd follow-up](CONSOLE_ASIO_RESEARCH.md) records
the separate Windows KS property interface, architecture-specific ASIO
notifications and matching DHS stem-format imports. It likewise changes
no running driver or hardware state.
The [Digi installer/legacy ASIO follow-up](DIGI_INSTALLER_ASIO_RESEARCH.md)
rules out the USB co-installer as a 003 setup bridge and traces legacy Digi
ASIO to a matching x86 DirectIO dependency, including logical clock properties.
The [DirectIO backend follow-up](DIRECTIO_RESEARCH.md) connects those APIs
to the 003-aware Hedges DSI/DAL path and verifies logical-to-register clock
translation, clock-status reads and monitor coefficient/channel mapping.
The macOS kext and helpers remain the primary Mac implementation references;
no additional mandatory transport binary was identified.
The [Mac personality follow-up](MAC_PERSONALITY_RESEARCH.md) authenticates
the matching Mac Kessel serializers, recovers localized extended-display
resources, verifies that its firmware images match the Windows companion,
and distinguishes the Pro Tools launcher from the supplied host framework.
The [Mac host-framework investigation](MAC_HOST_RESEARCH.md) now follows the
two Hedges host adapters into DAE logical ports and named CoreMIDI endpoints,
including their callbacks, separate asynchronous path and transport-action
handling. It does not establish a new ownership handshake or audio-cut fix.

##### Build 48 host-informed candidate (prepared, not activated)

Prepared bundle: `build/digi003-candidate48/ASFW.app`. App and embedded driver
report bundle version `48`; driver architectures are `x86_64 arm64e`.
Ad-hoc signatures pass strict/deep verification. Signed driver SHA-256:
`4a1f3e0a347ace0888d8305805d121690ea4807b00082ce46305a442849e7737`.
This is a local experimental candidate, not a notarized release.
The installed build 46 and staged build 47 binaries remain unchanged.
Nothing was installed, launched, activated or sent to the 003.

Build 48 retains build 47's features below and adds an explicit **system-display**
probe from the earlier authenticated DAE sender. It uses family `00`, not the
native personality LCD's family `02`. It is not a proven ownership switch.
Selector `1020`, request version 1, and the 40-byte request/eight-byte reply
sizes are unchanged; new command kind 9 requires build 48 for transmission.
Queue acceptance still does not mean hardware execution.

System-display addresses are decimal `0..7` and `16..23`. Regular cells take
up to seven printable ASCII characters, padded with spaces. Cells 7 and 23
have six meaningful characters, mask `7E` rather than `7F`, and an unused byte
deterministically padded with a space. Invalid addresses, characters, flags
and extra fields are rejected. Native/raw LCD behavior is unchanged.

Prepared previews, safe without a driver connection:

```sh
build/digi003-console-send48 --lcd-text 0 "Native"
build/digi003-console-send48 --system-lcd-text 0 "System"
build/digi003-console-send48 --system-lcd-text 23 "123456"
# Expected last vector:
# F0 13 00 40 17 7E 00 31 32 33 34 35 36 20 F7
```

Prepared read-only capture tool: `build/digi003-console-capture48`. It is a
byte-identical copy of the signed build-47 decoder, not a new input protocol.
The signed sender is freshly rebuilt from the current source.

Hardware test order, **after explicit approval to install/activate**:

1. Confirm running version/hash, then capture an idle baseline and sustained
   playback logs before sending feedback. Audio cuts remain unresolved; retain
   the build-46 wire diagnostics rather than masking zero-DBC failures.
2. Capture native buttons, touch, faders and encoders without automatic echo.
3. Test a single known LED/ring, then native LCD text. Use the control stream;
   Pro Tools' endpoint labels and DAE logical-port numbers are not wire slots.
4. Separately try one system-display cell by adding `--transmit-feedback` to
   one preview command. Observe which display changes and whether it persists;
   compare normal and last-cell widths before sending multiple cells.
5. Test motors only with separate `--allow-motor` approval and hands clear.
   No firmware updates, clock/register experiments, unattended moves or automatic
   retries belong in this initial qualification.

No audio geometry, PCM conversion, clock policy, restart policy, pacing or
automatic initialization traffic changed. Both DriverKit architectures build.
The existing SCSI/AVC ownership and reset-timing analyzer warnings remain.
Validation: 52 focused CTest entries pass, covering packet parsing, native
feedback/input, queue/port behavior, capture and both CLI suites; the signed
final sender separately passes all five CLI unittest methods. Static host
evidence verifies 3,020 instruction addresses across 34 selected functions.
These are offline checks, not hardware qualification.

**Build 48 LCD hardware qualification, 2026-10-25:** after installation and
activation, the owner confirmed the timed native/system text sequence on the
003 Console during playback. Decimal addresses `0..7` map left-to-right across
the top row and `16..23` across the bottom row for both families. All 16 native
labels and all 16 system labels appeared in separate corresponding cells.
Native clearing blanked both rows. System cells 7 and 23 displayed `123456`,
then `OK` with no stale digits and no neighboring-cell changes. Cell 0 showed
native `NATIVE`, system `SYSTEM`, then native `BACK` in the same location
without leftover characters. Final native and system clears left both rows
blank. Every command was accepted; the final queue was empty with no rejected
requests. This qualifies those ASCII examples, addressing, row-end padding,
clearing and sequential family replacement in the tested state, not every
printable/extended glyph, native seven-character row-end behavior, ownership
switching, stopped-stream operation or long-term stability.

**Initial extended-glyph probe, 2026-10-25:** native cell 0 received raw
character codes `80..86` hexadecimal through selector 1020, with ASCII
`80-86` in adjacent cell 1. The owner's photo shows distinct visible extended
glyphs, including katakana, while the adjacent ASCII label remains readable.
Both commands drained without rejection. This confirms visible high-bit
character delivery for this sample, not exact Unicode assignments, the entire
`80..D2` resource map, or general Unicode support. The photo is retained as
owner-supplied session evidence; no glyph table was copied into production.

The subsequent `87..8D` sample produced visible katakana in cell 0, but the
owner reported that the adjacent `87-8D` label partly disappeared; their
14:20:00 photo shows the glyph cell retained and only the final `D` of the
label remaining. The saved build-48 driver ring contains eight zero-DBC
receive rejections, including one at approximately 14:19:42 local time,
followed by the established CoreAudio restart path. Earlier rejections
predate extended-glyph probing. Wall times are derived from the current
Mach absolute-time/wall-clock offset. The nearby restart is a correlation,
not proof of the LCD-clearing mechanism or a glyph-triggered audio fault.
Do not qualify this sample's persistence or conceal the issue with automatic
repainting. Further display writes were paused to preserve evidence.

The [stop/restart investigation](STOP_RESTART_RESEARCH.md) now traces the
full CoreAudio recovery register sequence, distinguishes local queue clearing
from LCD-clearing messages, and compares the original Avid stop handshake.
Offline tests confirm that no display clear/replay is synthesized on restart,
while a queued partial SysEx can be discarded. The specific device-side
partial-clearing mechanism and zero-DBC root cause remain unproved.

##### Build 47 native surface candidate (prepared, not activated)

Prepared bundle: `build/digi003-candidate47/ASFW.app`. It reuses the known-working
host application, with bundle version 47 and the new driver embedded; it was
not copied to `/Applications`, launched or activated. Driver architecture is
`x86_64 arm64e`, bundle version `47`, and the signed driver SHA-256 is
`4358cfec668a98d36dc9714fecf790d9e09f171f9ee16aa737cbe023f2fdeb65`.
Ad-hoc signatures passed strict/deep verification. This is a local test build,
not a notarized distribution. Existing unrelated static-analyzer warnings
in SCSI reference counting, AV/C stream ownership and reset timing remain.

Build 47 adds a validated native-command API on selector `1020`, version 1.
The shared [`SurfaceCommandRequest`](../../Wire/Digi003/Digi003SurfaceCommand.hpp)
is 40 bytes and encodes one complete native message before anything enters
the existing control-stream queue. Unused fields, unknown versions/commands
and invalid ranges are rejected. Motor commands require a separate permission
bit. The eight-byte reply acknowledges queue acceptance only; it does not
report hardware execution, readback or drain. There is no automatic retry.

No audio geometry, PCM conversion, clock policy, restart policy or queue pacing
was changed. Selectors `1018`/`1019` retain their existing ABI. Previously
supported typed CLI commands still use `1019` unless `--native-driver` is
specified. New commands use `1020` and require build 47 or later for actual
transmission; all previews run without opening a driver connection.

Prepared controls:

- Ten-bit motor position, range `0..1023`, channels `0..7`.
- Plain, RedGreenSwitch and RedGreenLed property encodings, preserving their
  different off rules. Class codes are `0`, `1`, `2`; property `0..2` is a
  binary-derived selector, **not a hardware-qualified color name**.
- All four ring lookup patterns by discrete step. Modes `0..2` have steps
  `0..10`; mode `3` has steps `0..5`.
- Meter lit bits masked into both planes, and level/peak steps `0..4`, clip,
  and normal/alternate plane masks. No speculative meter decay timing is used.
- Printable ASCII LCD text up to seven characters, padded with spaces;
  existing raw seven-byte/high-bit support remains available.
- Bounded host-driven flashing: `--flash PULSES PHASE_MS`, up to 20 pulses,
  phase duration `100..2000` ms. This is an explicitly chosen test cadence,
  not a recovered firmware blink mode. It alternates the requested LED state
  with its class-specific opposite and finishes in the requested state.
  Interruption restores that requested state if transmission succeeds.
  A send failure aborts with an error; physical restoration is not guaranteed.
- Native input decoding in the read-only capture tool: switches, fader touch,
  ten-bit fader positions, relative encoders/jog and clamped shuttle.
  Running status, fragmentation and realtime interleaving preserve column-zero
  release. Parser state resets on capture loss or stream/epoch/DBC changes.
  Raw capture records remain in the output alongside typed events/errors.

Preview examples (these do not transmit, including the motor example):

```sh
build/digi003-console-send47 --motor-fader 0 512
build/digi003-console-send47 --led-property 10 19 1 0 1
build/digi003-console-send47 --ring-pattern 0 3 5
build/digi003-console-send47 --meter-planes 0 31 15 24
build/digi003-console-send47 --meter-levels 0 4 0 1 0
build/digi003-console-send47 --lcd-text 0 "Track 1"
build/digi003-console-send47 --button-led 0 2 1 --flash 3 250
```

For an approved hardware trial, append `--transmit-feedback`. Motors additionally
require `--allow-motor`; this is a manual-position probe, **not touch-aware DAW
automation**. Keep hands clear and do not feed unattended values to it.
New/native commands reject `--clear` rather than silently combining a queue
reset with a motor/feedback transaction. Clear separately if necessary.

Read-only decoding, when we resume testing:

```sh
build/digi003-console-capture47 --label native-controls --seconds 15 --decode
# Offline decoder input is raw MIDI bytes, not capture JSONL:
build/digi003-console-capture47 --decode-file recorded-midi.bin
```

`native_input` events have `kind`, zero-based `column`, `row` and signed `value`.
Switch value is `0/1`; fader value is `0..1023`; encoder/jog value is relative;
shuttle value is `-7..7`. Numeric error values follow
[`SurfaceInputError`](../../Wire/Digi003/Digi003SurfaceInput.hpp).
Errors are explicit and cause a failed decode run rather than successful
inference from missing data. Receiving a switch does not trigger an LED echo.

This candidate provides the proven native primitives and safe manual test
surfaces. It does not invent unresolved center-indicator/color/firmware commands,
automatically attach Logic, or reproduce Pro Tools-specific session/plugin/window
policies. The existing mapping-driven CoreMIDI bridge remains opt-in and unchanged.
Host-side cache/repaint/touch arbitration for a future automatic DAW adapter
must use that adapter's actual desired state and connection lifecycle; the
one-shot command API does not pretend to supply those policies.
Audio cuts remain unresolved. Preparing/signing a bundle is not installation
or physical validation.

Validation: 30 focused ASan/UBSan-backed CTest entries passed, covering the native
encoders/decoder, raw capture ring, queue/port pacing, four-rate PCM/CIP
preservation and both offline CLI suites. Four original physical recordings
also replayed successfully through the compiled decoder: 669 typed events,
including 649 fader-position events and 20 switches/touches. No hardware was
accessed during replay or sender previews.

After preparing the build, further Ghidra/import/resource tracing identified
three companion Intel HEX CODE images and a DAE-to-DSI hardware-engine chain.
See [external dependency findings and the next files to load](EXTERNAL_DEPENDENCIES.md).

[`Digi003SurfaceFeedback.hpp`](../../Wire/Digi003/Digi003SurfaceFeedback.hpp)
implements the binary-derived formats described in
[Ghidra evidence](#ghidra-evidence-native-control-surface-serializers-2026-10-23).
It is a pure, allocation-free encoder: no bus access, implicit channel mapping,
driver state changes or automatic output. It rejects out-of-range fields rather
than masking invalid input into another address.

The existing sender now accepts these commands. **They preview by default**,
without opening a driver connection, clearing a queue or transmitting bytes:

```sh
# Hardware-tested: ring/meter IDs 0-7 correspond to channels 1-8.
build/digi003-console-send --ring-bitmap 3 0x400
build/digi003-console-send --ring-bitmap 3 0
build/digi003-console-send --meter-bitmap 3 0x1f 0
build/digi003-console-send --button-led 7 2 1
build/digi003-console-send --lcd-bytes 0x13 "54 72 61 63 6B 20 31"
```

| Command | Fields |
| --- | --- |
| `--ring-bitmap ID BITMAP` | ID 0-7, 11-bit bitmap 0-2047; zero clears the ring |
| `--meter-bitmap ID SEGMENTS STATE` | ID 0-15; `SEGMENTS` = final plane B, `STATE` = final plane A, each 0-31; physical colors unverified |
| `--button-led COLUMN ROW FLAGS` | Column 0-15, row 0-31; two independent flags encoded as 0-3, not named blink modes |
| `--lcd-bytes ADDRESS "xx ..."` | Serialized address 0-31 and exactly seven source bytes; high bits are packed automatically |

Numbers are decimal unless prefixed with `0x`. LCD source bytes are hex. Supplying
the entire seven-byte cell avoids guessing the original DLL's length-field
semantics; callers must pad shorter text themselves. Addresses 0-7 select the
upper row for channels 1-8; 16-23 select their lower row. Other addresses and
extended character-set behavior remain unverified.

The meter parameter names are historical: the original component computes
plane A as `litBits & maskA` and plane B as `litBits & maskB`. The CLI accepts
those final planes directly. They are not named automation or blink settings.
See the [native protocol reference](NATIVE_PROTOCOL.md) for masks, thresholds,
component classes and host-driven flashing.

Appending `--transmit-feedback` explicitly queues the typed message through the
existing control-port path; these commands reject Port 1/2. Use only during an
approved hardware trial with monitoring low and hands clear. `--dry-run` always
overrides transmission, including `--transmit-feedback` and `--clear`, and also
works with the existing raw `--send`:

```sh
build/digi003-console-send --ring-bitmap 3 0x400 --transmit-feedback --dry-run
```

Preview output is JSON with `dryRun`, `length`, `clearRequested`, and hexadecimal
`bytes`. It does not claim hardware success. Actual transmit output retains the
existing queue-counter JSON; enqueue acceptance still does not prove drain or a
visible response. Existing raw `--send`, `--status`, `--clear` and port selection
retain their behavior. No running-driver update is required for these user-space
encoders.

Validation includes known wire vectors, exhaustive ring/meter/button field
combinations, display high-bit round trips, invalid-input rejection, and offline
CLI regression tests. Packet-producer tests send complete generated ring, meter
and display messages at all four rates, recover their bytes from slot zero, and
compare every CIP and PCM byte against a producer without feedback. These tests
do not hardware-qualify the commands.

Automatic Logic feedback and the mapping-driven Swift bridge remain unchanged:
unverified fields must not be silently enabled as a live mapping. Audio-cutout
diagnostics also remain unchanged. No hardware output or driver installation
was performed during codec implementation; subsequent coordinated hardware
tests are recorded in the Ghidra-evidence section below.

The version-2 sender in this tree requires the rebuilt driver to be staged and
activated before use. Port 1/2 feedback routing is not yet hardware-verified;
do not treat the sample messages as confirmed mappings.

On 2026-10-22, DriverKit build 44 was installed and marked enabled. The
previous build-43 server remained in `terminating for upgrade via delegate`,
and IORegistry still showed its server process attached; a version-2 selector
request therefore returned `kIOReturnBadArgument` through that old process.
After the approved reboot, the attached server's process path and IORegistry
CDHash matched build 44, and version-2 Port 1 status requests succeeded.

**MIDI Map A1 batch probes (2026-10-22):** the user confirmed
`A:1 Standard MIDI Map`, Bank off, and audio playing. Batch 1 sent
`Bn 0E 7F` for `n = 0...7` through Port 1. All 24 bytes left the queue;
the user observed only a quick MIDI In indicator flash, not Mute LEDs.
Matching `Bn 0E 00` messages were sent and the queue drained. Batch 2
repeated those on/off messages through Port 2; the user reported no visible
change after the on batch, and both batches drained. Driver dequeue counters
do not establish delivery to a particular physical destination or LED.
Those two MIDI Map probes did not establish Mute LED feedback; the subsequent
native-mode trials below did.

**Verified hardware results (2026-10-22):** with audio streaming, sending
`90 00 40` lit the Select 1 LED and `90 00 00` turned it off;
`90 00 41` lit Select 2 and `90 00 01` turned it off; `90 01 40` lit
the Solo 1 LED and `90 01 00` turned it off; `90 00 42` lit Select 3 and
`90 00 02` turned it off; `90 00 43` lit Select 4 and `90 00 03` turned it
off. A batch of `90 00 44` through `90 00 47` lit Select 5-8 together, and
`90 00 04` through `90 00 07` turned them all off. Likewise,
`90 01 41` through `90 01 47` lit Solo 2-8 together, and
`90 01 01` through `90 01 07` turned them all off. This confirms the
on/off pattern for Select 1-8 and Solo 1-8; it does not establish a complete
LED mapping or whether other controls use the same convention. All tested
three-byte messages were accepted and transmitted by selector 1019.

The candidate `90 02 40` did not visibly change Mute 1 when that LED was
unlit. A batch of `90 02 41` through `90 02 47` likewise produced no visible
change on Mute 2-8; the corresponding low-value messages were sent afterward.
Raising Fader 1 to midpoint and retrying `90 02 40` also produced no visible
change; Fader 1 was then restored to zero. A later `90 02 7F` candidate
changed the Mic/DI Input 2 indicator instead of Mute 1 (corrected user
identification). `90 02 00` did not turn that indicator off; it remains lit.
Those failed candidates did not establish Mute LED feedback; do not assume the
Select/Solo output values generalize. Avoid further messages with column `0xF`
at this address: the Mic/DI effect is not a Mute LED mapping.

**Verified native Mute LED feedback (2026-10-22, build 44):** after the user
turned MIDI Map A off and confirmed the console had settled with audio playing,
Batch 3 sent `90 02 (10|c)` for `c = 0...7`, followed two seconds later by
`90 02 (20|c)`. The user reported all eight Mute LEDs lit. Isolation trials
confirmed `90 02 c` turned all eight off, `90 02 (10|c)` did not light them,
and `90 02 (20|c)` lit all eight steadily. Sending off values for columns
`1,3,5,7` left only physical Mute LEDs `1,3,5,7` lit; direct on values
`21,23,25,27` relit physical LEDs `2,4,6,8` without another `10|c` batch.
Thus, on Port 3 (Control), Mute strip `c+1` uses `90 02 (20|c)` for steady
on and `90 02 c` for off, independently of the input press bit `0x40`.
All on/off batches drained. The user confirmed the final off batch cleared
all eight indicators. This verifies
indicator addressing, not a change in DAW mute state or audio muting.

**Native View and automation LED batches (2026-10-22, build 44):**
with MIDI Map A off and audio playing, Batch 4 sent
`90 rr 2A` for Console View rows `00,01,02` (Pan, Send, Insert) and
`90 rr 2B` for Channel View rows `00,01,02,03` (EQ, Dynamics, Insert,
Pan/Send). The user confirmed all seven indicators lit steadily, then all
seven turned off with corresponding values `0A` and `0B`. Batch 5 sent
`90 rr 2A` for rows `0D...13` (Input, Write, Read, Touch, Off, Latch,
Suspend); the user confirmed all seven lit steadily and then turned off
with corresponding `90 rr 0A` messages.

Batch 6 sent `90 rr 2A` for rows `03...07` (Position A-E) and
`90 rr 2D` for rows `00...04` (Flip, Mstr Faders, Bank, Nudge, Zoom).
The user confirmed all ten lit steadily and all ten turned off with
values `0A`/`0D`. Batch 7 sent `90 rr 2E` for rows `00...05,0C`
(Plug-in, Mix, Edit, Loop Play, Loop Rec, QuickPunch, Mem Loc); all seven
were reported steadily lit and then off after corresponding `90 rr 0E`
messages.

Batch 8 sent `90 rr 2B` for rows `04...08` (Page Left, Page Right,
Master Bypass, ESC, Display Mode) and `90 rr 2C` for rows `00,01,02,05,06`
(Enter, Undo, Save, Rec Arm, Meter). The user counted nine lit indicators,
with Meter uncertain, and reported they all cleared without user action
about 30 seconds later, before any off batch was sent. The cause of that
clear is unknown; transmit counters had not reset. Explicit corresponding
off messages drained. An isolated `90 06 2C` Meter candidate then produced
no visible LED; `90 06 0C` was sent afterward and drained. Meter feedback
is unresolved, and its separate indicators must not be assumed to share
the button's input address (subsequently resolved in Batch 12 below).
These are group-level observations, not isolated
trials of each row, and do not establish any DAW mode change.

Batch 9 sent `90 rr 2D` for rows `05...0D` (arrows followed by Utility,
MIDI Edit, MIDI Recall, Fader Mute, Focus). The user saw five indicators lit
and clarified that Left, Right, Up, Down have no LEDs. All five utility LEDs
were confirmed off after `90 rr 0D` for rows `09...0D`. Do not target the
four arrows in subsequent LED probes.

Batch 10 sent `90 rr (20|c)` for rows `00,01`, columns `0...7`. The user
confirmed all sixteen Select/Solo LEDs lit steadily. Corresponding
`90 rr c` off messages drained; later the user reported all LEDs off in
native mode following the Batch 11 off messages.
Together with the isolated Mute trials, this establishes `0x20` as a working
steady-on state for all three strip-button rows. Earlier `0x40` results do
not establish the meaning of that bit or a blink mode.

Batch 11 tried `90 03 2C` and `90 04 2C` as Meter-indicator hypotheses.
The user instead observed MIDI Map A and B lit, and confirmed both off with
the display in native mode after `90 03 0C` / `90 04 0C`. Isolated trials
established the non-obvious order: `90 03 2C` lights MIDI Map **B** while
the display remains native; `90 03 0C` clears B; `90 04 2C` lights MIDI
Map **A**, again without leaving native mode. The user explicitly confirmed
the B-off/A-on transition. A final `90 04 0C` drained (restoration awaiting
observation). These are LED feedback addresses, not observed input packets:
physical MIDI Map switches did not report input in the earlier captures.
The user named the separate Meter indicators Left, Right, and Auto.

Batch 12 sent `90 rr 2C` for rows `07,08,09`; the user reported all Meter
indicators lit. Following a `90 rr 0C` clear batch for those rows, isolated
trials established:

| Indicator | On (steady) | Off |
| --- | --- | --- |
| MIDI Map B | `90 03 2C` | `90 03 0C` |
| MIDI Map A | `90 04 2C` | `90 04 0C` |
| Meter Left | `90 07 2C` | `90 07 0C` |
| Meter Right | `90 08 2C` | `90 08 0C` |
| Meter Auto | `90 09 2C` | `90 09 0C` |

The user identified Left alone, then Right alone, then explicitly confirmed
Auto alone with Left/Right off. All transitions drained. The final Auto
off message drained; the next baseline answer reported none lit. Meter's
input-button address `90 06 ...` is not its three indicator addresses.

**Input/monitor indicator trials (2026-10-22, monitoring volume down):**
the user reported no input indicators initially lit and approved testing.
Batch 13 sent `90 rr 2F`, rows `00...07`, targeting alternating Mic/DI
and HPF indicators for inputs 1-4. All eight lit. The user heard no sound
with monitor level off; this does not establish that analog routing was
unaffected. Corresponding `90 rr 0F` messages drained; the next baseline
answer was "none." The input-2/3/HPF addresses remain group-level evidence,
not individually isolated output mappings.

With no monitor indicators initially lit, Batch 14 sent `90 rr 2F` for rows
`0A...0F` (monitor Mute, Mono, Alt CR, Aux In, 3/4->HP2, Aux In->7/8).
All six lit, but the user also observed two indicators near strip 4, under
Pan/Send, marked "-3 (or Tch)" and "-42". After all six corresponding off
messages, the first answer was "all off." The extras were reported again
with only rows `0A...0C` on, with row `0A` alone after that half-batch's
off messages, and with rows `0B,0C` on after row `0A` off. Those intermediate
clears were not observed independently and do not establish which message
caused the extras. After a final full rows `0A...0F` off batch, the user
explicitly reported the monitor LEDs off but the extras still lit. Do not
claim reliable restoration or isolated monitor LED addressing. Further
monitor probes are paused pending investigation of the persistent lights.

The user then quit Spotify: the 003 displayed Offline. After reopening Spotify
and playing music, the extras did not return. The first subsequent isolated
`90 0A 2F` remained queued and was explicitly cleared without transmission.
On the user's requested retry, all three bytes drained; the user again saw
the two extra indicators. This clean-baseline trial links that monitor-Mute
candidate to the extra lights, rather than merely carrying over an earlier
batch. `90 0A 0F` was sent afterward and drained; physical state after this
last off message has not yet been reported.

The [Sound On Sound 003 review](https://www.soundonsound.com/reviews/digidesign-digi-003)
confirms that the vertical per-strip LED bar graphs are separate from the
encoder rings and can display either audio levels or track automation status.
Its automation section specifically describes the Meter Auto mode selecting
the automation-status display. Thus the reported "-3 (or Tch)" and "-42"
lights belong to the dual-purpose channel display, not additional monitor
button indicators. The byte-level relationship between monitor feedback and
these segments is still unknown; no bitmask or meter codec is established.

The user read the five paired ladder labels top-to-bottom as
Wrt/0, Tch/-3, Lch/-6, Rd/-12, and -42 (no automation abbreviation for
the bottom segment). The extras are therefore the second and bottom
segments of that ladder; their illumination alone does not establish a
DAW automation mode. A subsequent `90 0A 00` full-zero clearing hypothesis
drained, but the user reported both segments still lit. Neither this value
nor the monitor-button off value is a verified meter reset command.

After another user-confirmed Spotify stop/start reset, an isolated
`90 0A 0F` off-only probe drained and the user reported "all off."
This establishes that this off candidate did not create the meter pattern
from a clean baseline, even though it did not clear the pattern after an
on probe. Monitor testing remains provisional rather than a verified
independent LED feedback path.

**Clean input/monitor feedback pattern (2026-10-22, build 44):**
from the clean off-only baseline, `90 0A 3F` lit monitor Mute alone, with
no other LEDs, and `90 0A 1F` returned all lights to off. A six-message
batch of `90 rr 3F`, rows `0A...0F`, then lit all six monitor/routing
indicators steadily with no extra meter/encoder lights. The matching
`90 rr 1F` batch turned all six off with no extras remaining. Thus prefer
these tested values over `2F`/`0F` for monitor feedback.

The same test was repeated for rows `00...07`: all eight Mic/DI and HPF
indicators lit steadily with `90 rr 3F`, no extras, and all eight turned off
with `90 rr 1F`, again with no extras. Monitor volume remained down, so
these observations establish visible feedback, not unchanged analog routing.
The added `0x10` bit distinguishes the clean monitor on value from the
candidate that lit meter segments. Its general protocol meaning is not yet
known; do not treat it as a verified global meter-disable or namespace bit.

#### Preferred button/status LED feedback after the batch trials

**Individual-address caveat (later meter investigation):** an isolated
`90 0A 20` lit physical Select 4, and `90 0A 00` cleared it, from a
user-confirmed all-off baseline. The table below preserves the earlier
group-level results; it is not a verified per-button output codec.
Do not derive isolated output addresses from the input row/column table.

All messages below use Port 3 (Control), native console mode, and an active
audio stream. Values and row/column numbers are hexadecimal. For the first
three strip rows, `c = 0...7` is physical strip `c+1`. For the remaining
main-panel groups, `c` is the fixed column in the table. Main-panel on/off
values are `20|c` / `c`; input/monitor values are specifically `3F` / `1F`.

| Indicators (in row order) | Rows | Column | Steady on / off |
| --- | --- | --- | --- |
| Select 1-8, Solo 1-8, Mute 1-8 | `00`, `01`, `02` | `0...7` | `90 rr (20|c)` / `90 rr c` |
| Console View Pan, Send, Insert | `00...02` | `A` | `90 rr 2A` / `90 rr 0A` |
| Position A-E | `03...07` | `A` | `90 rr 2A` / `90 rr 0A` |
| Input, Write, Read, Touch, Off, Latch, Suspend | `0D...13` | `A` | `90 rr 2A` / `90 rr 0A` |
| Channel View EQ, Dynamics, Insert, Pan/Send | `00...03` | `B` | `90 rr 2B` / `90 rr 0B` |
| Page Left, Page Right, Master Bypass, ESC, Display Mode | `04...08` | `B` | `90 rr 2B` / `90 rr 0B` |
| Enter, Undo, Save, Rec Arm | `00,01,02,05` | `C` | `90 rr 2C` / `90 rr 0C` |
| MIDI Map B, MIDI Map A | `03,04` | `C` | `90 rr 2C` / `90 rr 0C` |
| Meter Left, Right, Auto | `07,08,09` | `C` | `90 rr 2C` / `90 rr 0C` |
| Flip, Mstr Faders, Bank, Nudge, Zoom | `00...04` | `D` | `90 rr 2D` / `90 rr 0D` |
| Utility, MIDI Edit, MIDI Recall, Fader Mute, Focus | `09...0D` | `D` | `90 rr 2D` / `90 rr 0D` |
| Windows Plug-in, Mix, Edit; Loop Play, Loop Rec, QuickPunch; Mem Loc | `00...05,0C` | `E` | `90 rr 2E` / `90 rr 0E` |
| Mic/DI 1, HPF 1, Mic/DI 2, HPF 2, Mic/DI 3, HPF 3, Mic/DI 4, HPF 4 | `00...07` | `F` | `90 rr 3F` / `90 rr 1F` |
| Monitor Mute, Mono, Alt CR, Aux In, 3/4->HP2, Aux In->7/8 | `0A...0F` | `F` | `90 rr 3F` / `90 rr 1F` |

Group trials verify that the named sets lit and cleared, not every
one-to-one row assignment within each set. Mute alternating patterns,
MIDI Map A/B, Meter Left/Right/Auto, and monitor Mute also have isolated
evidence above. Do not interpret indicator writes as executing button
functions, changing DAW automation, or establishing live Logic integration.
The unexplained roughly 30-second Batch 8 clear, individual channel meter
segment commands, encoder rings, and displays remain separate open items.

**Subsequent meter investigation (native mode, build 44):** with audio
playing, monitoring down, hands clear, and all meter/encoder LEDs initially
off, `90 01 2F` lit HPF 1 only. After `90 01 1F`, `90 0A 2F`
reproduced monitor Mute plus strip 4 Tch/-3 and -42 segments. The sequence
`90 00 2F`, then `90 00 1F 90 0A 1F`, left all LEDs off; which
message cleared the segments was not isolated. Next, `90 02 2F` lit
Mic/DI 2 only; after `90 02 1F`, `90 08 2F` produced no visible light.
Finally, `90 0A 20` lit Select 4 only and `90 0A 00` restored all LEDs
to off. All probes drained. A simple middle-byte segment-bitmask model
is not established. The isolated Select-4 result requires re-examining
the output addressing independently of the input map.

Continuing isolated trials: `90 0A 21` lit Solo on physical strip 5,
not the predicted strip 4; `90 0A 01` cleared it, with all LEDs reported
off. `90 0A 2E` produced no visible light. The user requested returning
to batch testing. A Mackie-style pressure batch `D0 vv`, with
`vv = 0C,1C,...,7C`, produced no visible response; corresponding
`00,10,...,70` values followed. A poly-pressure batch `A0 nn 1F`,
`nn = 00...07`, likewise produced no visible response, followed by
`A0 nn 00`. These unsuccessful probes do not establish supported formats.

A native batch `90 nn 4A`, `nn = 0C...0F`, lit only physical strip 4's
encoder-center LED. A clearing batch `90 nn 1A` over the same four
addresses did not extinguish it. A subsequent isolated `90 0E 5A` also
left it lit. The four-message on batch has not been isolated in this
trial, and the center LED remains on; no verified ring reset or general
encoder-ring codec exists yet. All these requests drained.

The user stopped/restarted Spotify through the 003 Offline state and
confirmed the center LED cleared. The first half-batch alone,
`90 0C 4A 90 0D 4A`, then lit the same strip-4 encoder-center LED.
Neither `90 0C 0A 90 0D 0A` nor a later `90 00 4A` cleared it.
After another Spotify Offline/start reset, isolated `90 0C 4A` lit
strip 4's encoder-center LED. With that center already lit, a batch
`90 0C vv`, `vv = 48...4F`, produced a report of Alt CR on; no additional
ring pattern was reported. After `90 0C 1F`, the user reported all LEDs
off. However, repeating isolated `90 0C 4A` lit the center again, and
isolated `90 0C 1F` then failed to clear it. Thus `1F` is not a reliable
center-off command; the earlier all-off observation cannot be attributed
to it alone. All requests drained. The center remains lit after this
isolated repeat.

Stop-controlled sweeps on active build 45: a session-local helper first
verified physical Stop press (`90 09 4E`) without transmitting. Subsequent
sweeps sent one three-byte `90 rr vv` candidate at a time, verified queue
drain, waited about 750 ms, and polled console capture for Stop. Capture
loss/discontinuity aborts the sweep; output is bounded and pending bytes are
cleared on exit. Stop does not extinguish latched LEDs. These are sequential
cumulative-state trials, not isolated address mappings.

- From all encoder lights off, row `0C`, values `40...48`, ended on physical
  Stop after nine messages. The user saw only encoder 4's center. `4A` had
  not been sent, so that indicator is not uniquely triggered by `4A`.
  Human reaction time prevents attribution to the last candidate (`48`).
- With that center left on, row `0C` values `49,4B...4E`, then rows
  `0D...0F` values `40...4E` (50 messages), produced no new visible response.
- Rows `08...0B`, values `40...4E` (60 messages), produced only a report of
  Meter Auto lit, with no new encoder light. Its individual trigger was not
  isolated.
- The next pass sent only `90 04 40...45` (six messages) before automatic
  abort on receive discontinuity. The user reported no new encoder lights.
  The queue was empty afterward, and LED tests were paused at the user's
  request to prioritize the recurring audio cutouts.
At the end of those blind trials, no general encoder-ring or reliable
center-off codec had been established. The subsequent binary-derived ring
codec and hardware observations are recorded below; the separate center
indicator remains unresolved.

#### Ghidra evidence: native control-surface serializers (2026-10-23)

Read-only MCP analysis of the owner's `003.dll` found concrete output
serializers, rather than guessed SysEx. This is a 32-bit x86 Windows PE
control-surface module, not the macOS FireWire driver. Its SHA-256 is
`5beb5170c25658d357e259b49aa0fb0c7e781d73b86e18a51066308ab581f1c9`.
RTTI identifies `TKessel_App2HWCLedMessage`, `...LedRingMessage`,
`...LedMeterMessage`, `...ScribbleStripMessage`, and `TKessel_Rotary`.
Imported `HWC.DLL` methods are not implemented inside `003.dll`; the matching
owner-provided dependency has now also been analyzed in a separate project.
The consolidated [native protocol reference](NATIVE_PROTOCOL.md) records
its lifecycle, flashing, caching, value conversion and meter behavior.
The following addresses belong to `003.dll`, at image base `65000000`.
`HWC.dll` uses the same image base, so the consolidated reference qualifies
every evidence address by module.
These formats were first established in this binary; subsequent hardware
observations are recorded below. Unobserved fields remain unqualified.

**Hardware observations (2026-10-23):**

- Ring component IDs `0...7` map left to right to physical encoders `1...8`.
  A sequential sweep of bitmap `0x7FF` followed by `0` at every ID lit each
  complete ring and cleared it before the next. The user confirmed the order
  and all eight dark at the end. On encoder 1, individual bits descending
  `0x400,0x200,...,0x001` move a single light from the left end to the right
  end. Any separate center indicator remains unverified.
- Meter component `0`, segments `0x1F`, state `0` lights all five channel-1
  ladder segments. With state held at zero, isolated segment bits `1,2,4,8,16`
  move bottom to top: `-42`, `Rd/-12`, `Lch/-6`, `Tch/-3`, `Wrt/0`.
  Zero segments clears the ladder; the user confirmed darkness between
  individual steps and at the end. A subsequent all-segments-on/off sweep
  confirmed meter IDs `0...7` map left to right to channels `1...8`, with all
  dark at the end. IDs `8...15` and state bits remain unverified.
- Display address `0` showed `TEST001` above channel 1 on the upper row;
  address `16` showed `TEST002` on its lower row. Labels `CH01TOP...CH08TOP`
  at addresses `0...7` and `CH01BOT...CH08BOT` at `16...23` confirmed both
  rows and channel order. Seven ASCII spaces at each of these sixteen
  addresses cleared both rows; the user confirmed all blank.
- All commands above used the control route; the transmit queue drained.
  Visible responses were confirmed by the user, not inferred from counters.

**Audio-cut interaction observed during display testing:** the user reported
an audio cut and loss of the `CH02` portion of `CH02TOP`. Rewriting address `1`
restored the complete label. This establishes recovery by a full-cell rewrite,
not the cause of the corruption. Build `46` was confirmed activated. Its saved
driver ring contains four `digi-dbc` rejects with observed DBC zero and subsequent
restart requests at driver times `119.350`, `163.158`, `413.525`, and `694.771`
seconds. For each, `[DigiRxWire]` reports matching wire-header and DMA payload
lengths (`312`, `464`, `236`, and `464` bytes), with transfer status `0x8451`.
The latest event is consistent with the reported cut, but exact display-byte
timing was not captured. This evidence argues against header-only packets with
stale DMA tails for these rejects; it does not prove payload ownership or
establish whether feedback contributed. No restart/DBC workaround was applied.

**Encoder rings:** `65014EE0` (thunk `65002AB8`) is the second virtual entry
of `TKessel_App2HWCLedRingMessage` at `6505FA60`. The constructor at
`65007AB0` sets its bitmap at object offset `0x10`. Its serializer writes
exactly seven bytes:

```text
F0 13 02 00 A B F7
A = ((bitmap >> 4) & 0x78) + componentID.lowByte
B = bitmap & 0x7F
```

The component ID occupies object offsets `6...9`; its low byte is not
masked by this serializer. Hardware testing above confirms zero-based IDs
for the eight physical encoder rings. For this eight-channel range,
the packing accommodates an 11-bit bitmap and a three-bit channel index.
The serializer's constants and shifts were cross-checked in x86 disassembly.
This is evidence for the exact `F0 13 02` prefix in this module, not a claim
about a standard manufacturer identifier or firmware-update protocol.

The rotary send override at `650084C0` (thunk `6500150F`) constructs this
message using its component ID at `rotary+8` and bitmap at `rotary+0x52`,
then dispatches it through its I/O manager. The rotary constructor at
`650081B0` installs four display-mode lookup tables:

| Table address | Entries | Values (hex) |
| --- | --- | --- |
| `6505F8F0` | 11 | `400 600 700 780 7C0 7E0 7F0 7F8 7FC 7FE 7FF` |
| `6505F91C` | 11 | `400 200 100 080 040 020 010 008 004 002 001` |
| `6505F948` | 11 | `7E0 3E0 1E0 0E0 060 020 030 038 03C 03E 03F` |
| `6505F974` | 6 | `020 070 0F8 1FC 3FE 7FF` |

These establish bitmap-based moving-dot and filled patterns in software.
The observed descending-bit direction is left to right. Whether any bit drives
a distinct center indicator and mode names still require verification.
A zero bitmap serializes as `F0 13 02 00 id 00 F7`; this is a code-derived
ring-off command, verified on all eight rings, not a global surface reset.

**Vertical meters:** `65014FE0` (thunk `650021E4`), reached through the meter
message vtable `6505FA80`, writes seven bytes:

```text
F0 13 02 10 A B F7
planeA = *litBitsPointer & *planeAMaskPointer
planeB = *litBitsPointer & *planeBMaskPointer
A = ((planeA & 0x1C) << 2) + (componentID.lowByte & 0x0F)
B = ((planeA & 0x03) << 5) + (planeB & 0x1F)
```

The pointer roles are established by the message constructor and framework
property setters, not recovered original member names. The lit-bit, plane-A
mask and plane-B mask pointers reside at message offsets `0x10`, `0x14` and
`0x18`; the constructor is `65007CC0`. Both planes describe the same five
segments. Normal mode masks are `0x0F`/`0x18`; the alternate meter-display state
uses `0x03`/`0x1C`. Physical plane colors remain unverified; these are not
established automation/blink flags. `TKessel_LedMeter` construction at
`65008570` supplies cumulative values `0,1,3,7,F`, peak values `0,1,2,4,8`,
thresholds `-3,-6,-12,-42` and clip bit `0x10` to the framework scale.
Decay and dirty-state synchronization are host-side behavior.

**LCD/scribble strips:** `65014F30` (thunk `6500390E`), vtable `6505FA70`,
serializes a 15-byte message:

```text
F0 13 02 40 address 7F highBits d0 d1 d2 d3 d4 d5 d6 F7
```

Seven source bytes are stripped to seven bits each; their original high bits
are packed into `highBits` from bit 6 down to bit 0. The address is the low
component nibble plus `0` when its second 16-bit component field equals `6`,
otherwise plus `0x10`. Hardware testing above establishes addresses `0...7`
as upper-row channels `1...8` and `16...23` as their lower row.
The serializer treats its `short` length field as the last included index
(`i > field` emits padding), not unambiguously as a character count.
Addresses outside those tested and extended character semantics remain unknown.

**Ordinary button LEDs:** `65014E20` (thunk `65003F85`) serializes
`90 (componentID.highWord & 1F) state`, where
`state = (lowComponentNibble) + 0x20*flag0 + 0x40*flag1`.
Plain Switch/LED sends use `flag0=on`, `flag1=0`. RedGreenSwitch selects
flags `2`, `1` or `3` for properties `0`, `1` or `2` when enabled, and zero
when disabled. RedGreenLed has a different class-specific property mapping;
see the detailed reference rather than assuming one universal color/off rule.
The framework implements flashing by changing host state over time, not by
establishing `0x40` as a firmware blink bit. Physical colors and every address
in the earlier cumulative batch table still require hardware qualification.

This evidence replaces blind Note On sweeps as the next basis for ring,
meter and display work. The zero-DBC audio cutout investigation remains
separate; this control-surface DLL does not itself establish its cause.

Linux reference-source check: upstream `sound/firewire/digi00x/`
`digi00x-midi.c` exposes physical MIDI ports and a console control port.
`amdtp-dot.c` transports raw MIDI bytes using `snd_rawmidi_transmit`
and `snd_rawmidi_receive`; those paths do not decode encoder turns or
encode LED-ring/display feedback. They establish transport, not a
hardware control-surface mapping.
The official 003 MIDI Mode Guide v7.3.1 was inspected for display/SysEx
documentation: it describes local LCD naming/editing and MIDI reception,
but no external LCD-write SysEx format was found. No display SysEx was
sent in these trials.

The candidate `90 0E 4A`, incorrectly selected as a Play LED hypothesis,
instead lit the center indicator on the fourth rotary encoder (the Play
button has no LED).
`90 0E 0A` initially turned that indicator off. `90 0E 4B` produced no
additional visible change while it was lit. Subsequent attempts with
`90 0E 0B`, `90 0E 0A`, `90 0E 00` and MIDI Note Off `80 0E 00` did not turn
it off. This address-to-indicator observation is not a reliable on/off
mapping; stop probing this indicator until its state can be reset safely.
The user confirmed these controls have no LEDs and must not be treated as LED
targets: Default; Shift, Opt/Alt, Ctrl/Win and Command/Ctrl; RTZ, Rew, FF,
Stop, Play and Record; Left, Right, Up, Down. The attempted Play-address
message lit the encoder-4 center indicator, not a transport LED.

**Verified motor result (2026-10-22):** after confirming all faders were
clear, `B0 00 40` moved Fader 1 to roughly its midpoint and `B0 00 60` moved
it to about 75% travel. No noticeable audio-level change was reported. These
samples confirm the expected position scaling for Fader 1. A subsequent
user-approved sweep drove all eight faders together through 0%, 25%, 50%,
75%, 100%, 75%, 50%, 25%, and 0%, with one second between targets; the user
reported all eight followed the sequence. The corresponding per-fader
messages were `B0 cc vv`, where `cc = ((position & 7) << 3) | (fader - 1)`
and `vv = position >> 3` for a 0-1023 position. The user noticed an
unspecified sound change lasting about half a second at the start of the
group sweep; no cause was established. The sweep ended with all faders at
0%.

Other LED addresses and state bits remain unverified until observed on hardware:

- Select/Solo lit with `90 rr (40|c)`; Mute required `90 02 (20|c)`.
  Do not generalize a single on-state value from the receive press bit.

Keep hands off the faders during any further motor probes.

### Raw MIDI/SysEx logger

```sh
swift tools/digi003-midi-logger.swift --list
swift tools/digi003-midi-logger.swift > /tmp/003-controls.jsonl
# Select exact CoreMIDI unique IDs when the bridge uses a different name:
swift tools/digi003-midi-logger.swift --source 123 --source 456 > /tmp/003-controls.jsonl
swift tools/digi003-midi-logger.swift --self-test
```

Default selection connects to every online source whose display name contains
`003` or `Digidesign`. These names are selection hints, not verified identities.
Explicit `--source` selection overrides name matching. Missing/offline sources
fail visibly; the logger never falls back to IAC or an unrelated MIDI interface.
The existing backend has no 003 CoreMIDI source yet: this utility cannot read
the reserved FireWire slot directly. Use the raw console-slot recorder above
until a verified MIDI handoff exists.

Each stdout line is a JSON object with this schema:

| Field | Meaning |
| --- | --- |
| `schemaVersion` | `1` |
| `event` | `midi_packet` |
| `sequence` | Process-local sequence starting at 1, across selected sources |
| `source` | `endpoint` (session-local CoreMIDI ref), `uniqueID`, `name`, `offline` |
| `receivedUTC` | Callback wall time in UTC with milliseconds |
| `receivedHostTicks` | Callback `mach_absolute_time`, as a decimal string |
| `packetHostTicks` | Original CoreMIDI packet timestamp, as a decimal string; `0` means unspecified |
| `byteCount` | Number of bytes in this packet |
| `hex` | All packet bytes, uppercase hexadecimal separated by spaces |

For example, this is **synthetic**, not a decoded 003 control:

```json
{"schemaVersion":1,"event":"midi_packet","sequence":1,"source":{"endpoint":100,"uniqueID":123,"name":"003 control","offline":false},"receivedUTC":"2026-10-22T03:30:00.000Z","receivedHostTicks":"1234567890","packetHostTicks":"0","byteCount":5,"hex":"F0 7D 01 02 F7"}
```

Records preserve CoreMIDI packet boundaries, not logical MIDI-message boundaries
or FireWire packet headers. A packet may contain several messages or only part
of a SysEx message; join fragments **per source** for later analysis. Preserve
running status and interleaved real-time bytes; do not interpret every packet
as a complete MIDI message. Raw tick strings preserve 64-bit precision in JSON
consumers; use the machine's `mach_timebase_info` to convert ticks, not an assumed
nanosecond scale.

Manipulate one control at a time: fader touch then slow sweep, encoder clockwise
then counterclockwise, separate button presses/releases, and transport controls.
Record the control names and action times separately. Nothing currently assigns
a control label, HUI/MCU meaning or manufacturer-specific SysEx interpretation.

The callback copies bytes to a serial output queue with a 4,096-packet bound.
Overflow or output-write failure terminates visibly with a nonzero exit rather
than silently dropping bytes; such a capture is incomplete. Diagnostics go to
stderr. Ctrl-C/SIGTERM disposes input ports and drains queued output. Sources are
selected at startup; setup-change notifications advise restarting after reconnect.
Normal capture sends no MIDI. `--self-test` creates a temporary virtual source
and sends only local test data to verify long SysEx, multi-packet traversal,
JSON fields and actual CoreMIDI receive delivery.

### Native 003 to Mackie Control adapter (2026-11-02)

[`tools/digi003-mackie-adapter.cpp`](../../../../tools/digi003-mackie-adapter.cpp)
is the first direct native-console adapter. Unlike the older mapping-driven
Swift bridge below, it does **not** need physical CoreMIDI console endpoints:

```
003 native slot-zero messages -> ASFW selector 1018 -> adapter -> virtual MIDI -> Logic
003 native feedback           <- ASFW selector 1020 <- adapter <- virtual MIDI <- Logic
```

The installed build-51 driver already supplies those selectors. No driver
replacement is needed. The adapter creates input/output endpoints both named
**ASFW Digi003 Mackie**, with stable IDs, and implements the MCU connection
query/confirmation using its own emulated identity. Native message decoders
and feedback encoders are reused from the driver headers.

Build and sign from the repository root:

```sh
mkdir -p build/digi003-mackie
xcrun clang++ -std=c++23 -Wall -Wextra -Werror -Wno-deprecated-declarations \
  tools/digi003-mackie-adapter.cpp \
  -framework CoreMIDI -framework CoreAudio -framework IOKit -framework CoreFoundation \
  -o build/digi003-mackie/digi003-mackie-adapter
codesign --force --sign - --entitlements tools/digi003-console-capture.entitlements \
  build/digi003-mackie/digi003-mackie-adapter
build/digi003-mackie/digi003-mackie-adapter --self-test
```

The self-test creates temporary local MIDI endpoints and verifies actual
bidirectional delivery. It never opens ASFW or starts the 003.

For an intentional live trial:

```sh
build/digi003-mackie/digi003-mackie-adapter --run
# Only after testing input and touch reporting:
build/digi003-mackie/digi003-mackie-adapter --run --allow-motor
# Diagnose fader/touch input, Logic position feedback and accepted motor targets:
build/digi003-mackie/digi003-mackie-adapter --run --trace-faders
```

`--run` starts a silent, output-only CoreAudio keep-alive on the ASFW 003 so
transport buttons remain usable while Logic is stopped. It enables native
feedback, but motor output requires the separate `--allow-motor` switch.
Keep the Surface Lab's live output off during the trial to avoid competing
display/motor commands.

In Logic, open **Control Surfaces > Setup**, manually install **Mackie
Control**, and assign both MIDI ports to **ASFW Digi003 Mackie**. Do not assign
the virtual control port as an instrument track's MIDI input. Choose the ASFW
003 separately in Logic's Audio settings for recording/playback.

| Direction | Initial implementation |
| --- | --- |
| 003 -> Logic | Eight faders (10-bit scaled to MCU 14-bit), touch/release, Select/Solo/Mute, relative encoders, jog wheel, rewind/fast-forward/stop/play/record, cycle, Flip, Zoom, up/down, assignment/modifier/automation buttons, Save/Undo/Enter/Escape. |
| Banking | Bank selects eight-track Left/Right; Nudge selects one-track Left/Right. Releases use the note chosen at press even if mode changes. |
| Logic -> 003 | Button indicators, encoder rings, 112-character MCU LCD updates mapped to two native rows, and approximate five-step meters with MCU decay and clip state. |
| Motors (opt-in) | Latest Logic position is cached. No motor output until that physical fader has reported its position; touch suppresses feedback and release applies the latest cached target. Updates are coalesced at 50 Hz. |

MCU does not reproduce Pro Tools' button-chord semantics: transport and
automation actions are those of Logic's Mackie implementation. Unmapped controls
(including Rec Arm mode, Master Faders, shuttle, local monitor/input controls,
plugin-page navigation and the MCU ninth/master fader) are not synthesized.
The MCU encoder-center LED has no mapped native counterpart yet. Meter values
are deliberately compressed to the native five-step representation.
Numeric volume text is shown only if Logic supplies it in MCU LCD messages;
the adapter does not invent a dB value from the fader's nonlinear position.
Without `--allow-motor`, no motor commands are sent, even when Logic supplies
position feedback. If a fader resists movement in that mode, do not force it:
trace touch/position events and check for another sender or retained console
motor state before enabling motor follow.

Build 51's audio timing remains independent of this MIDI adapter. Its 003
output safety offset is 10,144 frames at 48 kHz (211.3 ms), plus host IO
buffering. This is the current immutable-packet scheduling policy, not a
measured converter delay. Reducing the advertised offset without also reducing
the actual production lead can cause missing/late PCM; a coordinated low-latency
driver experiment is required before claiming Avid-like monitoring latency.

The queues are bounded; native TX pressure retains/coalesces feedback for retry.
Capture pages are drained without sleeping while a backlog remains. Capture
overwrite or contention loss is reported and resynchronized: held MCU notes,
learned positions and pending native feedback are cleared, and decoding waits
for a fresh status byte. Missing input cannot be reconstructed. Invalid framing
or a disconnected/stalled stream stops visibly, releases held MCU notes and
closes the keep-alive. Native
stream/DBC continuity changes release held notes and clear learned positions
and pending feedback; move each fader again to allow motor follow. After a
disconnect or driver reload, restart the adapter. Ctrl-C stops it; it does not
install a background service or change Logic's saved control-surface setup.

Validation: `Digi003MackieAdapterTests` covers exhaustive fader conversion,
touch/motor gating, native framing, button edges, banking, encoder direction,
LED/ring feedback, LCD fragments/padding, meter decay and MCU handshake.
The signed standalone tool passes its bidirectional CoreMIDI self-test.
**Live Logic/003 integration is not yet hardware-qualified.** First test
Play/Stop and Solo/Mute with motors off, then names/rings, then opt-in motors.

MCU wire details were checked against the
[TouchMCU protocol reference](https://github.com/NicoG60/TouchMCU/blob/main/doc/mackie_control_protocol.md).
This is original adapter logic, not copied controller firmware.

### User-space MCU bridge (older physical-endpoint route)

[`tools/digi003-virtual-bridge.swift`](../../../../tools/digi003-virtual-bridge.swift)
creates a virtual source and destination both named **Digi003 Virtual Bridge**.
Select these as the input/output of a manually configured Mackie Control in
Logic. The process runs without a window and can be managed by a user service
manager; it does not fork, install a LaunchAgent, or start automatically.

```sh
swift tools/digi003-virtual-bridge.swift --self-test
swift tools/digi003-virtual-bridge.swift --mapping /path/to/verified-mapping.json
# Optional standalone build:
swiftc -O tools/digi003-virtual-bridge.swift -o /tmp/digi003-virtual-bridge
```

The fader/touch mapping below is based on decoded console input and motor
probes; a complete control-surface mapping does not ship. The earlier logger
established a capture format, not the full proprietary message layout. Both
physical CoreMIDI endpoints must exist before starting; the daemon cannot
bypass the missing ASFW slot-to-MIDI handoff.

The core MCU table uses zero-based strip index `c` in `0...7`:

| Control | MCU bytes | Value |
| --- | --- | --- |
| Fader movement / motor feedback | `E0+c low7 high7` | 14-bit position, low seven bits first |
| Fader touch | `90 68+c vv` | `7F` touch, `00` release |
| Solo | `90 08+c vv` | `7F` press, `00` release |
| Mute | `90 10+c vv` | `7F` press, `00` release |
| Select | `90 18+c vv` | `7F` press, `00` release |
| Encoder turn | `B0 10+c dd` | `01...3F` clockwise magnitude; `41...7F` counterclockwise magnitude |
| Encoder-ring feedback | `B0 30+c vv` | Exact configured ring mode/value, not an encoder turn |

Rules explicitly specify `toLogic`, `to003`, or `both`. Non-fader rules match
exact bytes (except the scribble template below) and specify their MCU `value`. Separate rules describe press/release,
different encoder deltas, or different feedback states. Feedback is not assumed
to use the same proprietary message as a physical action. Touch, mute, solo and
select input values must be 0/127; feedback-only rules can also map other values,
such as blinking LEDs. MCU note-off on channel 1 is normalized to velocity-zero
note-on for reverse matching.

Mapping file schema:

- `schemaVersion`: `1`.
- `hardwareSourceID`, `hardwareDestinationID`: CoreMIDI unique IDs of the real
  console bridge ports, not the virtual MCU pair or IAC. The audit lists both
  directions; the logger lists sources.
- `rules`: array of 1...4,096 objects with `control`, `channel` (0...7),
  `direction`, `digiBytes`, and `value` (omit only for faders).
- `control`: `fader`, `touch`, `mute`, `solo`, `select`, `encoder`, `encoderRing`,
  `scribble`.
- `digiBytes`: a single complete MIDI message, represented as decimal bytes.
  Digi003 fader rules use `[176, -1, -2]`: `B0 cc vv`, with fader index in
  `cc & 7` and the 10-bit position `(vv << 3) | (cc >> 3)`. The bridge
  scales this position to/from MCU's 14-bit pitch-bend fader value.
  Scribble rules require exactly one each of `-3` through `-9` for seven text
  cells, in left-to-right order. Other rules must be exact.
  This fader packing is based on the decoded physical input and motor probes;
  other control packing, checksums or handshakes still require verified codecs.

This example uses the observed Digi003 fader and touch encodings. The other
button messages are synthetic placeholders and must not be pointed at real
hardware:

```json
{
  "schemaVersion": 1,
  "hardwareSourceID": 123,
  "hardwareDestinationID": 456,
  "rules": [
    {"control":"fader","channel":0,"direction":"both","digiBytes":[176,-1,-2]},
    {"control":"touch","channel":0,"direction":"toLogic","digiBytes":[144,3,64],"value":127},
    {"control":"touch","channel":0,"direction":"toLogic","digiBytes":[144,3,0],"value":0},
    {"control":"mute","channel":0,"direction":"toLogic","digiBytes":[240,125,2,1,247],"value":127},
    {"control":"solo","channel":0,"direction":"toLogic","digiBytes":[240,125,3,1,247],"value":127},
    {"control":"select","channel":0,"direction":"toLogic","digiBytes":[240,125,4,1,247],"value":127},
    {"control":"encoder","channel":0,"direction":"toLogic","digiBytes":[240,125,5,1,247],"value":1},
    {"control":"encoder","channel":0,"direction":"toLogic","digiBytes":[240,125,5,127,247],"value":65}
  ]
}
```

The codec is covered by exhaustive tests for all 1,024 Digi003 fader
positions on all eight strips and all 16,384 MCU positions. This is not yet a
deployable Logic setup: the driver currently exposes the slot recorder and
transmit selector, but the bridge still requires real CoreMIDI hardware
endpoints. A bounded slot-to-MCU/CoreMIDI handoff remains the next integration
step; do not substitute guessed endpoint IDs or run a motor-feedback mapping
on the real console before that path is in place.

The example button presses need corresponding verified release rules before
actual use. Input and feedback ambiguities fail validation. Unknown messages,
including MCU discovery/SysEx, log `UNMAPPED` on stderr and are not forwarded.
There is no automatic MCU handshake, transport, banking, or master-fader
implementation. Logic interoperability and physical motor feedback are not yet
qualified. No protocol state or hardware behavior is inferred from the example.

Each direction has its own running-status/SysEx framer, including real-time
interleaving. SysEx is bounded to 4,096 bytes; callback work is handed to a serial
queue bounded to 1,024 packets. Malformed data, overflow, or send errors stop the
process visibly instead of corrupting state. Timestamps are forwarded from the
packet completing each message; a split message is not timed to its first byte.
On Ctrl-C/SIGTERM, input endpoints are disposed, queued input drains, and
output resources are released. After a hardware reconnect, restart the process.
Self-tests only create local virtual endpoints and never target physical MIDI.

#### Feedback-loop protection and bounded display updates

All framing, touch state, caches, pending output and rate accounting belong to
one serial dispatch queue. CoreMIDI callbacks only copy packets into its bounded
ingress queue. No callback shares mutable fader/display state with another thread.

- Each motor-output fader rule requires verified physical touch **and release**
  input rules for that strip. On startup motors stay locked until an actual touch
  state is observed; touch and release each strip once if the device does not
  announce initial state. Unknown/missing release never times out into an unsafe
  motor unlock.
- Touch locks immediately when processed and cancels queued motor targets.
  Automation received while touched or within **150 ms after release** is discarded,
  not replayed later. Duplicate release messages do not extend the debounce.
  Fresh DAW feedback after the guard is required to move the motor.
- Identical physical fader positions and touch states are suppressed. An exact
  motor-position echo is suppressed for **250 ms**, but genuine moves while touched
  are always eligible. Relative encoder deltas are never deduplicated.
- Pending output is latest-value-wins per control. Already delivered identical
  values are suppressed; physical movements invalidate stale motor cache/targets.
  Sending is limited to one message per **10 ms**, with additional spacing to
  stay at or below **3,125 translated bytes/second**. This is a pacing target,
  not a claim about the unknown console FIFO capacity.
- Motor commands use immediate timestamps, preventing a future-scheduled command
  from executing after a later touch lock. Shutdown cancels pending motor/display
  targets instead of replaying them.

Encoder-ring updates use the existing exact `encoderRing` rules. MCU LCD writes
`F0 00 00 66 14 12 offset text... F7` update a 112-cell cache (two rows of
56 characters). Partial writes, including writes crossing strip/row boundaries,
produce complete seven-character strip updates, coalesced independently per strip
and row. The display cache starts as spaces. A `scribble` mapping sets `channel`
to the strip, `value` to row 0 or 1, and `direction` to `to003`; its verified
`digiBytes` template determines the actual console packet:

```json
{"control":"scribble","channel":0,"direction":"to003","value":0,"digiBytes":[240,125,-3,-4,-5,-6,-7,-8,-9,247]}
```

This is **synthetic non-commercial SysEx, not a 003 command**. Checksums,
manufacturer headers or other display encodings must be established from captures
and supported explicitly before real display use. Unmapped rows/values log errors
and are not sent. No 003 LCD capability is inferred by implementing MCU LCD input.

The pending display state is bounded to eight rings and sixteen strip-row entries;
repeated writes replace pending state rather than accumulating messages. The
1,024-packet ingress cap remains fail-stop on overload, with a visible error and
nonzero exit, rather than dropping touch releases or allocating unbounded memory.
Software cannot cancel motor commands already delivered to the hardware, nor
recognize an unreported physical touch; physical qualification is still required.
Tests cover the exact guard/echo thresholds, startup lock, duplicate filtering,
10,000-update coalescing floods, byte pacing, LCD boundaries and real virtual MIDI.

The owner's ASFW ROM Explorer dump on 2026-10-21 contains 104 bytes / 26 quadlets.
Its bus-info CRC and all four reachable directory/leaf CRCs validate. The complete
reachable tree ends at byte 104; this does not claim unused ROM address space was read.
Node ID and topology generation were not included with the manual capture.

- GUID: `00a07e0000aa0000` (not used as a per-unit serial-number match).
- Root vendor: `00a07e`; root model key absent.
- Unit directory: q11 / byte `0x2c`.
- Unit specifier: `0000aa`; software version: `000001`; model: `000001`.
- Unit descriptor: `" 003"` (leading space).
- Root vendor descriptor: non-minimal text descriptor containing `Digidesign`.

The test fixture retains every captured quadlet. Recognition uses vendor plus the
specifier/version/model and exact `" 003"` descriptor from the **same unit**, not a
vendor-wide fallback or a manufactured root model. The descriptor matters because
002/003 share numeric IDs in the reference. Rack/002 support is not inferred from
this capture.

## Pure protocol and capture helpers

`Digi003Registers.hpp` describes observed-protocol register addresses, rate codes,
clock source codes, and isochronous channel-word packing. It issues no I/O and
does not implement streaming command sequencing. Invalid values are explicit errors.

`../../Wire/Digi003/Digi003CaptureCodec.hpp` describes one post-CIP capture data
block: one leading MIDI slot followed by 18 PCM slots at 44.1/48 kHz, or 10 at
88.2/96 kHz. It reuses ASFW's low-aligned signed-24-bit big-endian PCM decoder;
the output is signed integer PCM, not normalized floats or left-aligned ALSA S32.
It ignores the high sample byte, matching the capture behavior of the reference.
It checks exact input/output sizes before writing. It does not parse CIP, decode
MIDI or schedule packets. Playback is implemented separately as described below.

## Behavioral references and licensing boundary

Read-only reference: Linux revision
`a804c5742bff224d4cb4d25dd383554d598be32b`,
[`sound/firewire/digi00x`](https://github.com/torvalds/linux/tree/a804c5742bff224d4cb4d25dd383554d598be32b/sound/firewire/digi00x):

- `digi00x.h`: register offsets and rate/clock enumerations.
- `digi00x-stream.c`: rate/channel tables, channel-word direction, and device
  session choreography. At the pinned revision, `finish_session` (line 125)
  writes command 3, clears channels, then waits 50 ms; `begin_session` (line 145)
  assigns channels and counts down from streaming state minus one, with 20 ms
  after each command (state zero starts at command 1).
- `digi00x-transaction.c`: notification address registration and lifetime;
  `snd_dg00x_transaction_reregister` writes the full host node/address as one
  eight-byte big-endian block at device offset `0x14`. Registration allocates a
  quadlet within `[0xffffe0000000, 0xffffe000ffff)`. `handle_message` acknowledges
  messages and preserves the last raw value; it does not define their meaning.
  Unregister removes the host handler, without a device-side zero-address write.
- `amdtp-dot.c`: capture layout, nonblocking/SYT-unaware transport, and the
  distinct playback DOT requirement.

The original foundation/control helpers independently express protocol facts and
reuse ASFW code. The later private playback experiment is the explicit exception:
it imports the original GPL transform/tables, preserving license and attribution.
It must not be represented as an independent Apache-licensed implementation.

## Dormant device-control milestone

`Digi003DeviceControl.hpp` is a serial, blocking control component for a future
family driver, not a registered backend. It uses ASFW's `ProtocolRegisterIO`
big-endian register commands and `TransactionRetry` lifetime/cancellation handling.
No command repetition or software busy retries are enabled here. Each register
wait has a default 1500 ms budget; clock inspection shares its caller-supplied
budget across all reads, and zero budget submits no request.
Settling uses monotonic deadlines and checks
cancellation/route validity every millisecond. These are not real-time guarantees.
The Default queue must remain free to deliver completions.

Its explicit stages are:

1. `InspectClock`: read-only local clock/rate and, when selected, external clock
   detection/rate. Absence of an external signal is distinct from a valid rate.
2. `Prepare`: only from idle, validate the requested rate and current clock,
   stop/clear/settle the device, write the rate, and verify clock/rate readback.
   All four reference rate codes are testable, **not hardware-qualified**.
   External-clock preparation is deliberately rejected; it never switches the
   user's clock source.
3. `AssignChannels`: requires caller-owned, distinct 0..63 playback/capture
   channels; program capture in the high half and playback in the low half.
   This component does not reserve bandwidth or isochronous resources.
4. `Enable`: recheck the clock and perform the bounded command countdown.
   Unknown states above 3 are explicitly rejected as an unqualified case, not
   clamped or treated as ready. `Enabled` only means control commands completed:
   the reference device transmits no packets until it receives host packets.
5. `Stop`: stop, clear channels even if the stop write failed, and settle.
   Only successful cleanup returns the component to idle.

Side effects are marked uncertain **before** issuing writes. Failures trigger
best-effort stop/clear on the same live route; the original error is preserved
and `LastCleanupStatus` separately exposes cleanup failure. Cancellation or a
reset defers cleanup rather than sending traffic to a stale/replacement node.
`NeedsCleanup` prohibits restart until explicit `Stop` succeeds. A bus write
already sent cannot be undone by cancellation; cleanup is not a hardware-verified
transaction rollback and does not restore the previous sample rate.

All calls and destruction must be serialized by the owner; another queue may
only set the atomic cancellation token. Cancellation must be followed by joining
the caller, clearing the token when safe, and explicit `Stop` on a still-current
route. A stale instance cannot rebind: rediscovery needs a new instance and
session/resource reconciliation. Bus/registry and token lifetimes must cover
calls and transport completion delivery. Destruction deliberately performs no
hidden bus I/O. Owned command callbacks capture no control-object pointer, so
late/duplicate completions cannot resume a cancelled sequence.

## Dormant notification and FamilyDriver milestone

`Digi003Notifications.hpp` implements ASFW's `ILocalAddressHandler` seam. It owns
weak references to lifetime-owned, route-pinned mailboxes; there are no callbacks
or raw pointers into the family. A mailbox's lock makes `Close` a delivery fence.
Address, source node, generation and registry route validity must all agree
before a message becomes an observation. Write-quadlet and four-byte write-block
messages are accepted; wrong types/lengths/alignment get explicit response errors.
Well-formed stale or unowned writes are acknowledged but never published.
Requests outside the window are left for other dispatch participants.

Messages remain **opaque last values with a receive count**, not OR-ed flags.
Zero is a valid observed value. No message is interpreted as clock lock, stream
readiness or a request to restart. Accepted raw messages are logged under
`[Digi003Notify]` for future hardware characterization. Fresh sessions use fresh
quadlet addresses; addresses are not reused during the handler's lifetime, even
after close, so delayed messages cannot cross session boundaries. Exhausting the
reference window returns an explicit error. Duplicate live route registration is
also rejected. The service must keep one handler per local dispatch, not create
one per family or per start.

`Digi003FamilyDriver.hpp` implements every `FamilyDriver` stage. It was initially
dormant; the experimental factory now composes it through the host session:

- Read-only geometry fills aggregate and per-stream fields consistently.
- Configure creates a mailbox before programming its endpoint in **one eight-byte
  block**; it then prepares the clock/control state. Failures close delivery and
  retain the primary error while exposing any device-cleanup failure.
- The adapter permits only 44.1/48 kHz single-stream duplex, matching the shared
  session's current 1x transport gate. This is an integration limit, not hardware
  qualification; pure helpers/control still describe 88.2/96 kHz.
- Channel assignment uses the session's actual IRM-assigned scalar channels.
  RX arming validates stage order without another write (the channel register
  programmed both directions). TX arming executes the device enable sequence.
- Health uses bounded read-only clock inspection. An external source or changed
  nominal rate is unhealthy for this internal-clock-only session; notifications
  never override that decision. `Confirm` verifies programmed state and clock,
  **not packet flow**. The later host-session binding adds independent packet
  readiness. Confirmation failures now return without stopping the device:
  the session must quiesce host contexts first, then perform cleanup.
- Stop policy asks the session to quiesce host contexts before device cleanup
  and IRM release. Every disconnect surface stops the duplex device, since
  separate CMP-style direction disconnects do not exist here. Failed cleanup
  prohibits restart. Stop closes local notification delivery even when
  cancellation or a stale route prevents device writes.
- Idle clock changes return `kIOReturnUnsupported` until their full session
  lifecycle is integrated. Destruction closes the mailbox but performs no I/O;
  the owner must call `Stop` and join/drain calls before destruction.

The notification address is not cleared on teardown: the reference supplies no
validated disable-address value. Closing the host mailbox and never reusing its
address safely discards late writes; it is not a claim that the device forgot
the pointer. Rediscovery constructs a new fixed-route family and reprograms a
fresh endpoint using the new local node. The registry must outlive dispatch and
all mailboxes. Handler and bus info must outlive families.

The eight-byte command reuses the production block-write path. Its completion
now captures the registry and fixed route directly, like `WriteQuadBE`, instead
of retaining `ProtocolRegisterIO::this`. Sanitizer tests exercise late delivery
after the command's owned IO copy and family have been destroyed.

The default build installs no handler and selects no protocol. Experimental
production wiring uses the existing `LocalRequestDispatch` and audio host;
the protocol and packet-readiness binding are described below.

## Qualification boundary

Host tests establish ROM parsing, exact matching, fail-closed runtime selection,
rate/clock/channel serialization, synthetic capture decoding, and scripted
device-control ordering, settling, failure/cleanup, cancellation, short reads,
timeouts, reset/disconnect, notification ownership/validation, family lifecycle
and late-completion behavior, plus playback vectors/state/framing and synthetic
packet-pipeline integration and host/session ownership. They do **not** qualify
any rate or prove audio on hardware.

Production wiring below connects these components, but only signed-build hardware
tests of physical playback/capture can justify enabling the standard catalog.
The opt-in build uses the existing `Supported` admission value strictly as an
experimental runtime gate; it does not set any formation's `hardwareValidated`.
No changes to the installed driver are required to run the host tests.

## Private GPL playback milestone

`../../Wire/Digi003/Digi003DotTransform.hpp` adapts `digimagic.c` from
[`x42/003amdtp` at aed4d8ab187d2a4ea63d9d3486852a6e1cea8ddc](https://github.com/x42/003amdtp/tree/aed4d8ab187d2a4ea63d9d3486852a6e1cea8ddc).
The original authors are Robin Gareus and Damien Zammit. The GPL notice and
copyright credits are retained. The C++ adaptation operates on the sample's
middle byte and keeps its state private. Its tail counter saturates at 15,
matching the original implementation's bounded behavior, rather than allowing
an unbounded zero run to wrap the offset.

`../../Wire/Digi003/Digi003PlaybackCodec.hpp` provides a dormant post-CIP encoder:

- One empty MIDI slot (`80 00 00 00`) precedes each frame's PCM slots.
- PCM uses the existing ASFW AM824 encoder: label `0x40`, low-aligned 24-in-32
  input with the upper byte masked. Only wire byte 2 is transformed.
- Transform state belongs to one playback stream and continues across channels,
  frames and packet-call boundaries. It is not reset for each data block.
- `Reset` and successful `Configure` explicitly reset the transform at a stream
  boundary; failed configuration preserves the prior configuration/state.
- Geometry covers 18 PCM channels at 44.1/48 kHz, or 10 at 88.2/96 kHz.
  The four-rate experimental session uses these layouts; none is hardware-qualified.
- The separate no-PCM `EncodeSilence` writes literal labeled zero samples,
  preserving transform state without advancing it. Actively encoding zero PCM
  is different when a previous sample left a DOT tail.
- All lengths and size arithmetic are validated before output/state mutation.
  Invalid operations return explicit `expected` errors. Zero-frame calls are
  allowed only after configuration. Output is byte-addressed, so unaligned
  storage is supported; caller-owned output must not overlap input samples.

Known-answer tests retain five original upstream vectors with GPL attribution.
A separately compiled, unmodified pinned upstream C implementation was used as
an oracle: **3,228,224 output bytes matched**, covering every ordered input-byte
pair followed by 32 zeros and a seeded million-byte stream with silence and reset
boundaries. The tests retain output fingerprints for offline regression checks.
Further tests cover frame/packet continuity, signed extremes, MIDI exclusion,
literal silence, long zero runs, reset/reconfigure, invalid-input atomicity,
size overflow, alignment and canaries.

This milestone established synthetic compatibility against the reference encoder,
**not physical playback**. The packet-pipeline milestone below adds packetizer
and float-buffer integration without selecting a live host backend.

## Dormant ordered packet-pipeline milestone

[`Digi003TxPacketProducer`](../../Wire/Digi003/Digi003TxPacketProducer.hpp)
composes ASFW's production `AmdtpTxPacketizer`, nonblocking cadence, CIP builder
and DBC counter with the GPL playback codec. It publishes complete, immutable
packets through `IAmdtpTxSlotProvider`. There is no new transport implementation
and no audio-content logic in Isoch.

The existing `ITxPayloadWriter` is intentionally **not** used: HAL can fill,
skip or revisit already-exposed frame ranges, while DOT must follow the
committed wire order. This producer instead:

- Accepts only the exact next packet/frame window; duplicate, skipped and
  out-of-order submissions fail before any slot acquisition or DOT mutation.
- Converts stable caller-owned float PCM (flat or absolute-frame-indexed ring)
  into ASFW's low-aligned signed-24 format, then encodes into private scratch
  bytes before copying to the acquired slot and publishing once.
- Reuses ASFW's clipping/rounding; explicitly converts NaN to zero before integer
  conversion. Missing host channels are zero-filled; excess channels are ignored.
  A null host view means reference no-PCM silence, not a NO-DATA bus cycle.
- Preserves DOT across packets and literal no-PCM silence. Successful
  configuration and explicit stream reset start a new DOT/cadence/DBC epoch.
- Emits 5/6 frames per cycle at 44.1 kHz and 6 at 48 kHz with DBS 19;
  11/12 at 88.2 kHz and 12 at 96 kHz with DBS 11. All use matching FDF,
  start-event DBC and SYT `ffff`. Maximum TX storage is 536 bytes.
- Leaves cadence/DOT/cursors unchanged when acquisition or destination validation
  fails. Publication failure is uncertain, so it latches a terminal fault:
  **stop/drain and reset**, never guess that failed publication sent no bytes.
- Does not expose payload bytes to the generic late-fill timeline. The packetizer
  is bound to a private, unexposed timeline only to satisfy its framing contract.

Calls are serialized by one owner, off the HAL IO thread. The caller guarantees
that supplied host frames remain stable for the call, and that acquired transport
storage is private until publication and retained until transmission completes.
Configure/reset are quiescent operations, **not** a transport cancellation API.
Stop and join the producer before detaching the provider or host mapping.
No caller/provider pointers survive a call. This helper has no bus route; the
eventual session owner must fence bus generations and stop contexts on reset.
Published counters establish provider admission only, not device readiness.

[`Digi003RxPayloadCodec`](../../Wire/Digi003/Digi003RxPayloadCodec.hpp) implements
`IRxPayloadCodec` and is exercised through the real `RxAudioPacketProcessor`:

- Validates configured rate/FDF, format, SPH/fraction/padding flags, DBS, channel
  geometry and whole data blocks before PCM mutation.
- Skips the leading MIDI slot and reuses ASFW's raw signed-24 float conversion.
  No DOT operation is performed on capture.
- An empty slot map selects Digi's intrinsic PCM order. Explicit maps use
  absolute wire slots 1..18 (1..10 at 2x); maps naming MIDI slot zero are rejected.
  Existing per-channel capture delay-line handling remains usable.
- Disallows the generic MPX-MIDI decoder: configuring that decoder for a Digi
  packet produces a geometry failure and MIDI discontinuity, not invented MIDI.
  Proprietary Digi MIDI event support remains unimplemented.
- Uses two opt-in receive-seam hooks (packet validation and MPX compatibility);
  existing codecs retain their default behavior. The shared processor also
  recognizes AM824 NO-DATA before PCM publication, even with trailing stale bytes.

Tests cover complete CIP/payload images, 8,000 cycles at each of the four rates
with exact one-second frame totals and DBC wrap, DOT continuity across changing packet
sizes, reuse of unaligned slot storage, no-PCM transitions, ring-buffer wrap,
clipping/NaN, missing/excess channels, retryable versus terminal failures,
duplicate/out-of-order submissions, reset and overflow. RX tests cover actual
PCM/timeline publication, malformed frames/headers/maps, delays, NO-DATA,
MIDI exclusion and unbinding. Existing RX/MIDI and catalog tests remain enabled.

At this earlier packet milestone these components were not selected. The next
section describes the standalone session binding; the final section describes
the newer, default-off production composition. No signed driver has been deployed.

## Dormant host/session binding milestone

[`Digi003DeviceProtocol`](Digi003DeviceProtocol.hpp) implements `IDeviceProtocol`
and owns [`Digi003HostSession`](Digi003HostSession.hpp), returned through
`AsFamilyDriver`. The session implements the existing `FamilyDriver` stage
interface by composing the actual Digi control/notification family with the
ordered TX producer and production RX processor. There is no alternative
start/stop orchestrator and no bypass of `RestartRoutine`'s catalog policy.

This is an **explicitly constructed, testable composition**, not a registered
`AudioDeviceHost` adapter or a new CoreAudio endpoint:

- `Initialize` is inert. `EnsureRuntimeStreamGeometry` uses an owned,
  callback-driven `TransactionRetry` read of the local-rate register. It does
  not block the Default queue, write the device or claim external-clock lock.
  In-flight duplicate preparation is refused. Cancellation/retirement completes
  pending callbacks once, invalidates the observation and discards late results.
  Transport supplies the register transaction's timeout; there is no software
  retry loop. Bus/registry lifetime must cover cancellation and late completions.
- Rate observations and runtime caps remain distinct from qualification.
  [`Digi003StreamGeometry`](Digi003StreamGeometry.hpp) shares caps construction
  with the control family and provides all four rate candidates:
  18 PCM channels/19 wire slots at 1x, 10/11 at 2x, explicit PCM slots 1..18
  or 1..10, nonblocking mode,
  zero advertised MIDI ports, and `hardwareValidated=false`. The normal
  `ValidatedOnly` configuration resolver refuses these candidates. No fallback
  profile ID or fabricated host model is published.
- `BindHost` borrows a validated, rate-matched float capture mapping/control block.
  Successful `Configure` starts a fresh non-reused instance-local epoch and
  resets capture frontiers, DOT, cadence, DBC and packet-readiness evidence.
  All TX, RX, host submission and completion calls carry the epoch.
- [`Digi003PlaybackFifo`](../../Wire/Digi003/Digi003PlaybackFifo.hpp) is an owned,
  preallocated 1,024-frame SPSC handoff. The HAL writer copies samples while it
  owns them; its source can be reused immediately afterward. Source flat/ring
  views, arbitrary host chunk sizes and missing/excess channels use the same
  conventions as the packet producer. Published frames cannot be overwritten
  until the sole consumer releases them, with acquire/release ownership.
- Before playback attachment, `Produce` emits reference no-PCM silence.
  `BeginPlayback` establishes the next host frame at the current packet cursor;
  it is a quiescent transition. Once attached, underrun returns `NotReady`
  without publishing silence, consuming data or guessing at DOT state. The
  queue owner must retry before its deadline or stop/restart on deadline loss.
  Full, duplicate, skipped or invalid host writes fail without partial admission.
  Acquisition failure preserves queued PCM; uncertain publication closes all
  stream admission until explicit stop/reconfiguration.
- `Receive` uses the production decoder/input writer, excludes proprietary MIDI,
  validates packet bounds and tracks data-block continuity before writing PCM.
  A DBC gap/duplicate or malformed packet closes admission; header-only/NO-DATA
  does not constitute packet readiness.
- Transport reports an exclusive TX **completion** cursor, bounded by actual
  publication. Provider admission alone is not proof of traffic. `Confirm`
  waits at most one second (off Default) for a completed TX packet and valid RX
  PCM, then verifies device clock/state through the real family. Cancellation,
  stale route and faults abort the gate. These are transport observations,
  not physical audio-quality or signal-routing qualification.

### Ownership and teardown contract

Control stages have one serialized, non-Default caller. TX production/completion,
RX and HAL submission each have one single caller; packet readiness may arrive
while the control owner waits. `Configure`, `BindHost`, `BeginPlayback` and `Stop`
require callbacks quiescent. The binding itself does not create threads or DMA.

The eventual host must close admission, stop/join host queues and contexts,
then call `StopDuplex` and release mappings/provider/protocol in that order.
`CloseAdmission` is an atomic rejection gate, **not a join**. An already-entered
callback must finish before unmapping or destruction. `Shutdown` permanently
retires admission and cancels discovery preparation without device writes; it
does not replace the explicit device stop. Destruction performs no hidden
register cleanup. A failed device stop retains the underlying cleanup-required
state and blocks another configuration.

Bus reset rejects the fixed route and every old epoch before touching borrowed
audio memory/provider storage. The protocol cannot mutate/rebind its family:
host reconciliation must stop/join and construct a new protocol on the new route,
with a fresh notification mailbox. Tokens are local to the retained instance;
callbacks must retain/name that instance, not forward old tokens to a replacement.
The notification dispatcher/registry/bus outlive protocols and queued completions.

Tests use the same scripted register bus as the family tests, the real control
stages, real packetizer/DOT codec and real receive processor. Coverage includes
asynchronous preparation/cancellation/destruction, exact 1x formation policies,
host-source reuse, arbitrary chunks into fractional packets, admission failures,
TX completion versus publication, bounded/concurrent readiness, DBC wrap/gaps,
stop/restart/reset epochs, failed cleanup and stale geometry invalidation.
The SPSC test exchanges 20,000 frames across repeated wraparounds on two threads;
host/session tests also pass under the repository's ThreadSanitizer option.

## Sample-rate mismatch investigation and build 38 guard

On 2026-10-21, a read-only snapshot of active build 36 after a requested
44.1 -> 48 kHz change showed:

- Driver time 2825.014: `RequestSampleRateChange 48000`, then
  `Digi003Family ... idle clock changes not integrated` and
  `kIOReturnUnsupported`. The hardware-rate transaction did not commit.
- Driver time 2890.334: both HAL stream formats report 48000, while the
  device/timeline and receive-derived ZTS still report 44100. Subsequent
  557/558-frame HAL writes repeatedly fail the owned handoff. This is a
  split-rate configuration, not proof of a crashed process.
- PID 26265 was alive and its binary matched build 36. The kernel records
  a provider force-close at 23:29:16 and a new driver launch at 23:29:37,
  with `crashed 0 time(s)`. The reason for that earlier close is not
  established by this evidence. A high wakeup-rate warning is not itself
  evidence of process death.

The core-side adapter already published only the observed rate. The ADK graph
could replace that with the profile's 44.1/48 kHz capabilities, and plain
`IOUserAudioStream` instances accepted stream format changes independently of
the failed device clock request.

Build 38 prevents this unsupported transition rather than pretending to implement
clock switching:

- Pin HAL nominal rates and both stream format lists to the observed 44.1 or
  48 kHz without overwriting the observation with a default. Refuse a graph at
  an unqualified/invalid observed rate.
- Reuse `ASFWAvcAudioStream`'s owner-validated callback for both Digi streams.
  Reject differing sample rates or PCM layouts before setting the stream format.
- Reject device and nub rate-change requests before staging a configuration
  window or mutating the coordinator's desired clock. Current-rate no-ops remain.
- Refuse stream start if HAL stream, nominal-device and timing rates disagree.
  Other device families retain their existing rate paths.

The physical 003 supports 44.1/48/88.2/96 kHz; this is distinct from the
experimental backend's currently streamable 44.1/48 kHz formations. High rates
need qualification of the reduced channel layout, transport resources and timing.
Safe rate switching also needs an atomic stop/program/read-back/rebuild/commit
transaction with rollback; it is not enabled by this guard.

Validation includes policy regressions at both 1x rates, explicit 2x/invalid-rate
rejection, the Digi receive regressions and a full dual-architecture DriverKit
build. Deployment and an Audio MIDI Setup rejection trial are separate hardware
steps; building this guard does not repair the already running build 36.

## Rate-switch implementation: first transaction milestone (build 39, historical)

Following the build 38 guard, build 39 added a serialized
`Digi003DeviceControl::ApplyClockIdle` transaction at 44.1/48/88.2/96 kHz:
inspect the prior internal clock, stop/clear/settle while idle, program the rate,
and read it back. An unchanged rate is read-only. External clock, active sessions,
invalid rates, failed stop and stale/cancelled routes are refused explicitly.

If programming or read-back fails, restore and verify the prior rate while the
route remains current. The original error is returned even after successful
rollback. `LastClockRollbackStatus` reports restoration separately. If rollback
cannot be established, the object remains `NeedsCleanup`; `Stop` cannot turn that
unknown clock state into a success-shaped idle session. Retire/rediscover rather
than restarting through uncertain hardware state.

The family's previously unsupported idle-clock stage initially delegated to this
transaction for 44.1/48 kHz and returns new caps only after verification.
HAL/device/nub rate-switch guards remain in place: this milestone is not the
complete cross-service CoreAudio commit/rollback transaction.

At that milestone, 88.2/96 kHz candidates remained protocol-unsupported pending
the transport and cross-service work below. Build 39 was not deployed.

Regression tests exercise all four register-rate transitions and reverse moves,
read-only no-ops, failed write with potentially changed hardware, read-back
mismatch, verified restoration, failed restoration, cancellation/reset fencing,
external clock, active state, failed stop, family caps and 2x admission refusal.
No hardware rate switch, driver activation or reboot is performed by this work.
Build 38 remains the separately staged guarded fallback.

## Four-rate transport and HAL transactions (build 40)

The experimental production path now implements 44.1/48/88.2/96 kHz throughout
the ordered transmitter, owned FIFO, host binding, family controls, publication,
and stopped-I/O HAL configuration transaction. This is software implementation
and synthetic verification, **not physical qualification of these rates**.
The default build remains disabled. The existing multirate validation build
settings permit the experimental catalog; no formation sets `hardwareValidated`.

| Rate | PCM channels each way | Wire slots | TX frames/cycle | TX max bytes | RX max bytes including receive prefix |
| --- | --- | --- | --- | --- | --- |
| 44100 | 18 | 19 | 5/6 | 464 | 624 |
| 48000 | 18 | 19 | 6 | 464 | 624 |
| 88200 | 10 | 11 | 11/12 | 536 | 720 |
| 96000 | 10 | 11 | 12 | 536 | 720 |

Slot zero remains reserved for proprietary Digi MIDI, not a generic AM824/MPX
port. Rate formations describe that reserved space through DBS and explicit
PCM slots, with zero generic MIDI slots/ports. No CoreMIDI endpoint is fabricated.
The FIFO stores up to 18 channels but exposes a dense, configured 10- or
18-channel view; DOT state follows actual wire samples, not padded FIFO storage.

The adapter publishes all four formations with the observed current rate and
route identity. The graph validates the complete Digi catalog before advertising
formats, including ten-channel stream formats at 2x. Maximum ring/channel
capacity is allocated once; stopped transactions switch the dense active view
between 12,288 frames at 1x and 24,576 at 2x without replacing memory objects.
Profile safety offsets scale with the packet coverage at the new rate.

The existing configuration state machine owns switching:

1. Resolve the target layout/timing before accepting the request; neither stream
   can independently adopt a different rate/channel count.
2. Request the ADK configuration window. Stop and join both host directions and
   the preparation callbacks before any clock or memory changes.
3. Read hardware clock/source on the nub control queue, pin the route, and apply
   the verified idle-clock transaction. `ReadRateObservation` reads actual
   registers, not a cached request, and confirms only internal clock.
4. Read back on the same route, install the matching endpoint formation, then
   project nominal rate, ZTS period, both current formats, channel names,
   latency/safety and direct-binding geometry in the stopped window.
5. Commit only after projection succeeds. On failure, make one bounded attempt
   to restore and verify the previous hardware and complete HAL configuration;
   otherwise keep the endpoint explicitly unavailable. StartIO still refuses
   mismatched stream/device/timing rates or channel counts.

The direct legacy nub rate setter remains guarded: a differing Digi clock must
use `ApplyRate`/`InstallRateFormation`, not bypass the host window. External clock,
unsupported rates, stale routes and unresolved transport-stop failures remain
refused. This does not add hot clock switching underneath active callbacks.

Regression coverage includes every old/new rate pair through stop/apply/rebind/
packet confirmation, exact frame totals/FDF/DBS/DBC at all four rates, real
production arm/prefill/prepare/WriteEnd with immutable owned PCM, partial first
packets and queue wraps, memory identity/capacity across layout changes, and the
real receive consumer establishing its initial zero-SYT clock inside the existing
500 ms budget at all four rates. Register error/rollback, reset, cancellation
and the generic configuration state-machine regressions remain covered.

Build 40 compiles for x86_64 and arm64e. Deployment still requires explicit
activation and a user-controlled reboot if macOS leaves the extension upgrade
pending. Before qualification, verify the loaded binary, hardware clock
readback, both HAL formats, actual pitch, receive/transmit cadence and sustained
playback/capture at each rate and across both directions of every rate change.
Build 38 is retained as a guarded fallback.

## Production wiring

`ASFW_ENABLE_DIGI003_EXPERIMENTAL` defaults to `0` in both the header policy and
`project.yml`. An explicit Xcode build setting of `1`, or the host-test CMake
option of the same name set to `ON`, opts in only the exact console identity
above. It is not a vendor-wide fallback and does not select the Rack or 002.
The default build remains inert. Nothing has been installed or activated.

The enabled path connects:

- The catalog, backend choice, discovery candidacy, explicit profile builder,
  factory and `AudioDeviceHost` adapter. AV/C remains `BlockAll`. Discovery
  reads the local rate asynchronously. Publication requires the correct observed
  18/19-slot or 10/11-slot geometry and publishes the four-rate experimental
  transaction catalog above, not external-clock streaming or MIDI ports.
- A service-owned notification router, retained by its local dispatch handler,
  installed before a family programs its eight-byte notification endpoint.
- Fixed-route protocol replacement on rediscovery. Retirement closes admission
  without issuing stale device I/O; existing session owners still cover host
  quiescence and teardown.
- The existing `SessionScheduler`/`RestartRoutine`, including actual IRM channel
  assignment, host-before-device stop, rollback and bounded readiness. The core
  session binds the existing core endpoint's snapshot, not an ADK-owned pointer.
  Confirmation requires actual TX completions, decoded RX PCM and established
  receive history from the same binding generation.
- ADK-owned `Digi003ProductionTx`: the actual prefill and preparation loop use
  the ordered packet producer. Prefill is DATA with literal no-PCM silence,
  not generic NO-DATA. `HandleOutputWriteEnd` immediately copies each exact HAL
  write into an owned 16,384-frame SPSC queue. The generic exposed-packet writer
  is bypassed, so published DOT bytes are never modified by a later HAL write.
  The HAL writer and preparation consumer have separate owners, no bus access,
  no callback-time allocations and no borrowed output-ring data between calls.
- The actual direct receive consumer selects the strict Digi codec, excludes
  the proprietary leading MIDI slot, and checks DBC before PCM publication.
  Packet arrival timestamps and frame counts feed the existing Receive hardware
  timeline and HAL anchor mailbox. Digi is SYT-unaware, matching the reference's
  `CIP_UNAWARE_SYT`: no received SYT value is fed into the generic cadence
  validator or marked as valid replay timing. `SYT=ffff` is not replaced or
  interpreted as NO-DATA; establishment requires consecutive data-bearing
  receive packets. The first build-35 silent hardware attempt received
  `SYT=0000`; incorrectly applying generic SYT validation reset the established
  receive timeline every ~32 ms and prevented the initial HAL timestamp.
  Regression tests now use that value, an initial NO-DATA packet and 5/6-frame
  44.1 kHz packet geometry, and require the first rate-appropriate ring-boundary
  anchor within the existing 500 ms startup budget at all four rates.
  Reset, binding replacement and malformed/discontinuous packets clear that
  evidence. This is an experimental arrival-clock model, not measured converter
  presentation timing.
- The controller async watchdog uses 1 ms ticks while an async transaction is
  outstanding or either isochronous direction is running, and 10 ms while
  idle. The lost-receive-interrupt fallback remains on a 10 ms wall-clock
  schedule, and the IRQ-stall probe remains at 100 ms independent of cadence.
  Timeout checks for a request submitted during an idle interval can therefore
  be delayed by at most one idle tick.

Playback keeps the HAL's absolute frame numbers. Before the first submitted frame,
packets carry no-PCM silence. Partial first packets have a silent prefix. Once
playback begins, missing frames wait only while ahead of the descriptor deadline;
late/discontinuous writes or a missed deadline fault the stream instead of
silently substituting samples. The profile declares a conservative scheduling
safety bound derived from packet coverage and the maximum client IO window.
Reported converter latency is explicitly **unmeasured (zero)**; it is not a
calibrated round-trip latency. Actual startup frame placement, oscillator drift,
long-running duplex, converter latency and scheduling headroom still require
physical hardware qualification. No formation is marked hardware-validated.

Production-path host tests exercise real ADK arm/prefill/prepare/WriteEnd functions
against the transport emulator: exact four-rate cadence and DBC over 16,000
cycles each, immutable packets, owned PCM versus an independent codec oracle,
and no receive-SYT dependency. The real RX consumer is exercised through clock
publication, DBC rejection and NO-DATA handling. Both build policies, observed
formation publication, shared readiness generations and concurrent queue wraps
are tested. ThreadSanitizer covers the production handoff as well as the
standalone session.

### Build compatibility and validation

The DriverKit 25.5 build conflicts are resolved without editing the SDK or generated
IIG code. Xcode and CMake use C++23; the six AV/C `std::add_sat` calls now share a
checked `size_t` offset helper with identical saturation semantics. Compile-time
boundary checks and runtime nested-reader/error-offset tests cover overflow.
The driver target loads standard `<new>` before DriverKit's unannotated
placement-new declaration, including in generated IIG translation units.

The full experimental **unsigned Debug driver** builds and links successfully
with Xcode's static analysis enabled for both `x86_64` and `arm64e`. The output is
a flat DriverKit bundle at
`build/digi003-production/products/Debug-driverkit/net.asfw.driver.dext`.
Its architecture slices and unsigned status were checked. Existing analyzer
warnings in untouched SCSI reference counting, AV/C stream ownership and reset
timing remain; a successful build is not a warning-free analysis result.

After the dialect change, ASan/UBSan passed 337 production/parser regression
tests with the standard selection policy and 71 enabled-policy tests.
ThreadSanitizer passed 32 host-session/handoff tests.
Those build/test results alone do **not** validate signing, installation,
Release/standard-arm64 builds or physical audio. Subsequent separately approved
local deployment and hardware results are recorded below.

### First successful silent HAL trial (build 36)

On 2026-10-21, the owner's Intel Tahoe machine ran the ad-hoc-signed experimental
build 36 after reboot. The running dext's version, signature and binary SHA-256
matched the staged build. At 44.1 kHz, 18-in/18-out and a 512-frame buffer,
`hal_geometry --io 5` completed 450 callbacks, all 512 frames. Callback intervals
had a median of 11,611.1 us, range 11,151.7..11,738.6 us and standard deviation
57.7 us. The client zeroed every output buffer and retained no captured audio.
Afterward the endpoint reported not running, the same driver process survived,
and CoreAudio logged stream shutdown with error 0.

This verifies successful short HAL startup and callback delivery after the
SYT-unaware receive fix, unlike build 35's initial-timestamp timeout. Driver-side
ZTS/replay/transport messages were not returned by the unified-log queries for
this run, so absence of recovery requests or transport errors is **not**
established. No separate clock-watch measurement was made. This is not acoustic
playback/capture, loopback, measured latency/drift, long-run stability or
reset/reconnect qualification. Physical outputs remained subject to the
silence-only trial's disconnection/power-off precaution; defaults and device
rate/buffer settings were not changed.

### Playback dropout investigation and receive bound (build 37)

The owner subsequently confirmed audible music playback through build 36.
Its retained driver ring records two receive-validation-triggered stream
restarts: the first after approximately 193 s of music playback, and the second
approximately 364 s later. Both used timing-loss recovery; the driver survived
and the bus generation remained 1. TX stop counters reported no underruns,
descriptor exhaustion or critical gaps. The generic `packet-status` reset
record lacked the rejected packet's details, so these observations do not
distinguish a DBC discontinuity from a receive-size rejection.

The receive pre-check incorrectly reused the six-frame TX cadence limit.
At the pinned Linux revision, `amdtp-stream.c`'s
`amdtp_stream_get_max_ctx_payload_size` and `amdtp_stream_get_max_payload` bound
receive packets by the rate's SYT interval (eight frames at 44.1/48 kHz), even
when `CIP_UNAWARE_SYT` disables timestamp interpretation. ASFW's existing
bandwidth calculation already uses that bound. Build 37 derives both receive
paths' size limits from the strict Digi RX codec instead: up to eight whole
19-slot frames (624 bytes including receive prefix/CIP). TX cadence and DOT
publication are unchanged. Oversize, malformed and discontinuous packets still
fault before PCM publication; continuity recovery is not disabled.

New host regressions reproduce seven/eight-frame rejection before the change,
then verify acceptance at both supported rates with DBC wrap and unchanged
epoch/readiness. Nine-frame packets and real DBC gaps still fail. A bounded,
anomaly-only `[DigiRxReject]` ring record distinguishes `digi-packet-size` from
`digi-dbc`, including size, expected/observed DBC, CIP words, receive timestamp,
drain correlation, descriptor and frame cursor. The existing bootstrap log
budget applies; no successful packet logging is added.

This corrects a reference-inconsistent receive limit, **not a confirmed root
cause of the two observed dropouts**. Build 37 needs deployment and sustained
hardware observation; use the read-only driver log ring (selector 1011) if the
unified-log mirror is unavailable.

Reproduce the unsigned experimental driver build (the persistent project option
remains OFF; this command opts in only for this build):

```sh
xcodegen generate
xcodebuild -project ASFW.xcodeproj -target ASFWDriver \
  -configuration Debug -sdk driverkit \
  -disableAutomaticPackageResolution -skipPackageUpdates \
  CODE_SIGNING_ALLOWED=NO ASFW_ENABLE_DIGI003_EXPERIMENTAL=1 \
  OBJROOT=build/digi003-production/obj \
  SYMROOT=build/digi003-production/products -jobs 4
```

```sh
cmake -S tests -B build/digi003-tests -DASFW_ENABLE_ASAN=ON
cmake --build build/digi003-tests --target Digi003FoundationTests Digi003DeviceControlTests Digi003PlaybackTests \
  Digi003PacketTests Digi003HostSessionTests RxAudioPacketProcessorTests IsochReceiveContextTests \
  AudioDriverTxProducerTests AudioDeviceHostTests AudioDeviceCatalogTests CatalogMatcherAgreementTests -j 4
ctest --test-dir build/digi003-tests --output-on-failure \
  -R '^(Digi003[^.]*|RxAudioPacketProcessorTests|MidiReceivePathTests|IsochRxTimingTests|AudioDriverTxProducerTests|AudioDeviceHostTests|AudioDeviceCatalog|CatalogMatcherAgreement)\.'
```
