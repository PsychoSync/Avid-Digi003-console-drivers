# Digi 003 build 48: stop/restart and partial LCD clearing

Investigated 2026-10-25 after the extended-glyph hardware probe. This pass
reads the current implementation and saved driver ring, and runs offline
tests. It does not trigger hardware stop/start, write device registers,
change the installed driver, or send additional surface commands.

The descriptions below characterize **build 48 / the legacy lifecycle**.
The default-off, staged-only candidate 49 adds the original-style handshake
described in [the audio lifecycle comparison](AUDIO_LIFECYCLE_RESEARCH.md);
it does not alter the historical captured ring or establish a cutout fix.

## Findings and confidence

1. **Confirmed in source and logs:** the zero-DBC receive fault causes a full
   CoreAudio StopIO/StartIO cycle, not merely a local decoder reset.
2. **Confirmed in source and offline tests:** ordinary stop/start does not
   synthesize an LCD clear, repaint, ownership SysEx or other surface message.
3. **Confirmed in source and offline tests:** start discards pending surface
   bytes and resets the packet producer. A partly emitted SysEx can lose its
   remainder. Queue "sent" counters measure removal into prepared packets,
   not completed DMA or physical device execution.
4. **Confirmed difference from recovered Avid Mac code:** ASFW stops host DMA
   before issuing device command 3; the original StopAudio sends command 0
   before stopping shared transport, then command 3. Startup also differs.
   This is a comparison lead, not proof the original ordering fixes LCD loss
   or zero-DBC packets.
5. **Unproved:** which device-side transition clears part of the LCD. The
   photo and nearby restart establish correlation, not firmware causation.

## Exact recovery path

The saved ring's latest fault is sequence 4723 at monotonic 2484.283543985 s,
approximately **14:19:42 local time**. Its CIP is `00130000:90020000` and
DBC is reported as expected 255 / observed 0. The subsequent entries show:

| Relative to rejection | Event |
| --- | --- |
| +0.08 ms | Runtime fault queued |
| +0.08 ms | Restart handed to CoreAudio |
| +0.91 ms | StopIO |
| +0.95 ms | Host receive stop begins |
| +0.98 ms | Host receive stop completes |
| +0.98 ms | Host transmit stop begins |
| +1.03 ms | Host transmit stop completes |
| +1.04 ms | Device stop begins |
| +53.40 ms | Device stop completes |
| +64.71 ms | StartIO |
| +208.02 ms | Host transmit context reports running |
| +244.40 ms | Session reports running, run 10 |

These are log-event intervals, not measured audible gap duration. Bus
generation remains 1 and the same host-to-device channel 0 / device-to-host
channel 1 is selected again. This event is not logged as a FireWire bus reset.
Stop summaries show zero TX underruns, critical gaps and descriptor exhaustion;
that does not prove the receive side or device firmware is correct.

The stop orchestration is in
[`StopRoutine::Run`](../../Session/StopRoutine.cpp). The Digi stop policy is
host-first in [`Digi003FamilyDriver`](Digi003FamilyDriver.hpp). The scheduler's
[`HandRestartToHost`](../../Session/SessionScheduler.cpp) requests the CoreAudio
cycle; [`Digi003HostSession::Stop`](Digi003HostSession.hpp) closes admission,
stops the family, then releases its borrowed binding.

## What is written to the 003

Register addresses below are full FireWire addresses. Quad values are shown
host-order; `ProtocolRegisterIO` sends them big-endian.

### Stop

After stopping host RX/TX, [`StopRegisters`](Digi003DeviceControl.hpp) does:

1. Write **3** to `FFFF:E0000004` (`StreamingCommand`).
2. Write **0** to `FFFF:E0000100` (packed isoch channels).
3. Wait **50 ms**.
4. Close the local notification mailbox and release host IRM resources.

Closing the mailbox is local; this stop implementation does not write zeros
to the device's notification-address register. No LCD packet is constructed.
Repeated Stop while already idle issues no additional control writes.

### Start

The family configure/assign/enable sequence does:

1. Read clock source `FFFF:E0000118` and local rate `FFFF:E0000110`.
2. Register a fresh local notification mailbox, then write its eight-byte
   address to **`FFFF:E0000014`**.
3. Read clock state again.
4. Repeat the stop-register recipe: command **3**, channels **0**, wait 50 ms.
5. Write the requested rate code to **`FFFF:E0000110`**, even if unchanged.
   In this 48 kHz run, the code is **1**.
6. Read clock/rate back, reserve host resources and assign packed channels.
   Playback 0 / capture 1 writes **`00010000`** to **`FFFF:E0000100`**.
7. Read clock and **`FFFF:E0000000`** streaming state. For a readback state
   of 3, write **2**, then **1**, to `FFFF:E0000004`, waiting 20 ms after
   each command. State 0 instead starts at command 1. The actual state values
   are not recorded in the saved completion-only async messages.
8. Start host RX/TX, wait for packet readiness and confirm clock health.

The ring's transaction completions and settling intervals are consistent
with this recipe, but they do not include an address/value dump. Therefore
the table is a source-backed recipe, not a captured FireWire bus trace.
No clock-source, optical-mode, monitor-gain or firmware-upload write is part
of this ordinary recovery path.

## Surface queue and interruption

[`ArmPrimaryTxProducer`](../../DriverKit/ASFWAudioDriverTxProducer.cpp)
creates a new
[`Digi003ProductionTx`](../../Wire/Digi003/Digi003ProductionTx.hpp)
on each arm. Configure resets packet/DBC/DOT state and clears the shared
[`ConsoleTransmitQueue`](../../Wire/Digi003/Digi003ConsoleTransmit.hpp).

That Clear only drops local bytes; it **does not send spaces to the LCD**.
The normal outgoing MIDI slot is `80000000` when the queue is empty.
Searching the production call sites finds the two explicit diagnostic
user-client send methods as queue writers. The stop/start path neither calls
the display encoder nor automatically restores the previous screen.

Two different interruption cases matter:

- **Still queued:** restart drops unsent bytes. If a SysEx prefix was already
  emitted, the trailing data/F7 can be lost. There is no synthesized F7,
  replay or clear packet.
- **Already prepared:** `TakeWord` increments `sentBytes` while the producer
  constructs packets. Stopping DMA can retire prepared packets before physical
  transmission. An empty queue is not an OHCI completion acknowledgment.

The glyph/label pair had already reached accepted=sent=2007 bytes,
pending=0, cleared=0 before the nearby fault; the same counters were observed
after this investigation began. Thus a newly discarded queue remainder does
not explain this particular label disappearance. Prepared-but-not-transmitted
bytes are also a weak explanation for a label the owner had already seen
correctly on the device. Device-side effects of the streaming transition are
the stronger next lead, but remain unproved.

The driver's one-shot interface has no retained desired LCD state. A future
DAW adapter may need explicit lifecycle-aware repainting, but adding automatic
repaint here would hide evidence without fixing the receive fault.

## Original Avid comparison

The previously authenticated Mac `Avid00Family` findings are in
[kernel/settings research](KERNEL_SETTINGS_RESEARCH.md#startup-stop-and-clock):

- `11DAC StopAudio`: command/status **(0,0)**, stop shared transport,
  command/status **(3,3)**.
- `11CC6 StartAudio`: reset transform, command/status **(2,0)**,
  rate/channels, command/status **(1,1)**, shared DCL scheduling.
- `13178 SetCommandWaitStatus`: polls status with 5 ms waits but has an
  ambiguous timeout-success behavior that ASFW should not reproduce.

ASFW's host-first stop policy deliberately quiesces callbacks before device
cleanup. It lacks the original pre-stop command-0/status-0 handshake, clears
the channel register, and writes rate during prepare before its enable
countdown. These are meaningful differences to investigate in a separately
gated candidate; they are not authorization to reorder live DMA or assume
command values are firmware "display ownership" enums.

## Receive evidence related to the cuts

The preserved ring has eight `digi-dbc` rejections, each reporting observed
DBC zero. Approximate local times:

`13:45:02`, `13:53:00`, `13:59:49`, `13:59:54`,
`14:11:52`, `14:11:56`, `14:15:15`, `14:19:42`.

Wall-clock conversion uses Mach absolute time and the current wall-clock
offset, so these are approximate rather than timestamped audio measurements.
Several faults predate extended-glyph probing.

All eight have successful OHCI transfer event `8451` and matching wire-header
and DMA-derived payload lengths. Their payload lengths represent 1, 4, 5 or
6 complete 19-quad frames at 48 kHz, not merely empty CIP headers. In the
latest event: `isoBytes=dmaBytes=464`, total record bytes 472, DBC expected
255/observed 0, six frames. Sample words are present in the diagnostic.
This rules out treating these particular records as header-only packets.
It does **not** prove the payload was correctly transmitted by the device,
exclude stale/misassociated DMA data, or justify ignoring DBC continuity.

The owner's 14:20:00 photo shows the extended glyphs retained while the
adjacent ASCII label is partly blanked. That is not sufficient to derive a
specific write mask, physical LCD ownership boundary or parser reset rule.

## Offline checks and next discriminating test

Two new tests pin down the investigated behavior:

- `Digi003Control.StopAndRestartRepeatStreamRegisterRecipeWithoutSurfaceWrites`:
  two mock cycles assert the complete write list, including repeated stop,
  rate 1, channels `00010000`, enable 2/1 and idempotent idle Stop.
- `Digi003ConsoleTransmit.RestartDropsPartialDisplayMessageWithoutSynthesizingClearOrReplay`:
  prepare the first two bytes of a 15-byte LCD message, reconfigure, verify
  the remaining 13 bytes are discarded, and inspect 64 new packets for empty
  MIDI slots rather than clear/replay/F7 messages.

All **54** selected control, console-transmit and production-TX tests pass.
Only tests and documentation changed; the installed signed build 48 is
unchanged.

The best next controlled hardware test is an owner-approved, time-marked
ordinary playback stop/start with distinct ASCII markers already visible,
no new feedback writes during the transition, before/after photos and the
saved ring. That separates a generic stream lifecycle effect from a
glyph-specific effect. To distinguish individual register effects, a later
instrumented candidate should log each register address/value and returned
streaming state; any alternate stop choreography should be explicitly gated.
Do not silently switch to a soft restart, ignore zero DBC, suppress recovery,
or guess an ownership SysEx based on this evidence.
