# Digi 003 Console Behavior Map

## 1. Scope and source

This is a behavior-level reconstruction reference for the **003 console** (not 003 Rack/Rack+), intended to guide a modern host application or driver. It records intended user-visible operation, not a FireWire/MIDI wire protocol, message encoding, timing guarantees, or undocumented firmware behavior.

**Source:** the user's local *003 Family User Guide.pdf* (196 PDF pages), text-extracted with PDFKit to `003-family-user-guide.txt`. Its title page identifies *003 Family User Guide*, Version 8.0.4; the copyright/legal page gives Part No. 9329-62649-00, Rev A 06/10. The consulted material is Chapter 4, Chapter 5, Chapter 11, Chapter 12, Appendix A, and console/surface-relevant items in Appendix E. Citations use the guide's **printed page numbers** (`Guide p. n`), not PDF page indices. Statements are paraphrased; switch names and short display strings preserve the guide's labels.

The guide describes what the console presents to an operator. It does not specify the underlying command protocol. The reconstruction implications in §11 distinguish documented facts from inferences.

## 2. Operating modes and startup

The guide names five powered states: **Standby**, **Pro Tools**, **MIDI**, **Third-Party Software**, and **Utility** (Guide pp. 37–38, 145).

| State | Entry/exit and behavior | Display/feedback | Evidence |
|---|---|---|---|
| Standby (offline) | On power-up, before launching Pro Tools or another supported application. The console can also enter MIDI mode from Standby. It is not a standalone MIDI router; MIDI still needs software routing. Monitor-section I/O remains available without the computer. | Top LCD row says **“003 Offline”**; **Monitor Mute** is lit. The guide defines the **1394** LED as the host-communication indicator, but does not state a separate audio-stream-absent indication. | Guide pp. 37–38, 41 |
| Pro Tools | Connect and power 003; ensure Monitor Mute is lit if needed; launch Pro Tools LE and open/create a session. The surface mirrors on-screen controls. MIDI I/O and Monitor section remain usable with session open or closed. | With Pro Tools open but no session: **“Open or create a new session”**; while loading: **“Loading a session”**; Workspace audition may show **“Working”**. With a session, two-row LCD and surface controls follow current views. | Guide pp. 37–38, 40 |
| MIDI | Press an unlit **MIDI Map A** or **MIDI Map B** to enter; this works from Standby, Pro Tools, or Third-Party Software. Press the lit A/B switch to exit. If edits are unsaved, the surface prompts for save. | Selected A/B LED lit; Bank LED indicates preset page 2 (lit) vs page 1 (unlit). | Guide pp. 38, 117–19 |
| Third-Party Software | Connect in Standby; configure CoreAudio (Mac), ASIO, or WaveDriver as applicable; mute monitor if needed, launch the application, then unmute. Playback routes to 003; input recording is supported via ASIO/CoreAudio. | Top row **“Working”**. MIDI ports are also available. | Guide p. 38 |
| Utility | Quit Pro Tools first; press **Utility**. Utility is unavailable while Pro Tools is running / in Pro Tools mode. Press flashing **Utility** to exit after leaving any test. | Utility flashes; top-level LCD offers **Version** and **Test**, with corresponding Channel View switches flashing. | Guide pp. 53, 145–46 |

**Power-up sequence in the guide:** lower output-device levels; start external drives and wait about 10 seconds; turn on control surfaces; MIDI/sync devices; 003; computer; then launch Pro Tools or other apps. Shutdown is the reverse general sequence, beginning by quitting apps (Guide p. 21). “Standalone/offline” here means the guide's **Standby** state; do not imply that Pro Tools control or MIDI routing runs without a host. For an interface not recognized, Appendix E advises checking cable connections and Hardware Setup; it also recommends a full restart in the proper order when Pro Tools will not launch (Guide pp. 168–69).

## 3. Top-panel control inventory

The table has **62 control entries/families**, grouped by physical section. Repeated strip controls are described once and apply to all eight strips. “Not specified” means the guide does not define that feedback/action; it is not permission to invent one.

| Control | Type | Primary action in Pro Tools mode | Modifiers / secondary action | Feedback | Guide page |
|---|---|---|---|---|---|
| LCD display / eight strip pairs | 2-row character display | Shows mode/status and, with session open, two rows (up to 6 characters each) for each strip. Bottom row varies by view (track/send/insert name, pan, level, or plug-in data). | Display Mode changes full-name/value presentation; see §§6–7. | Current view/status and Main Counter on top row in most views; names abbreviated at six characters. | 40–41, 47–48 |
| Display Mode | Switch | Temporarily shows full names or settings, depending on context. | Hold for temporary value display; **Command/Ctrl+Display** makes settings the default; press flashing switch to restore names. **Display+Channel Select** exposes full track/parameter name. | Flashes during a temporary display or when settings are the persistent default. | 41, 100–101 |
| Host “1394” | Status LED | Indicates communication established between unit and Pro Tools or another application over FireWire. | None specified. | Lit when host communication is established. | 41 |
| W Clk / S/PDIF / ADAT | Three sync LEDs | Indicate selected clock source. | None. | Corresponding LED on for selected source; flashes if that source is not established. All off means internal clock. | 41 |
| MIDI In / MIDI Out 1 / MIDI Out 2 | Three MIDI data LEDs | Indicate MIDI data present at each named port. | Active sensing is not shown. | Activity indicators; no color/pattern specified. | 41 |
| Channel Faders (×8) | 100-mm, servo-driven, motorized, touch-sensitive faders | Control track, Aux Input, Master Fader, MIDI, or Instrument levels, as assigned. In Console/Channel views they normally mirror Pro Tools volume faders. | **Flip** transfers eligible encoder assignments to the faders. **Fader Mute** parks/disengages motors, not automation/audio. **Default+Channel Select** resets a fader; add Opt/Alt (All) to reset all. | Motor follows automation while in Read/Write and not Off; LCD can show values. Touch sensing is also tested in Utility. | 42–43, 101, 109, 112 |
| Rotary encoders (×8) | Rotary encoder | Controls pan, send level, insert or plug-in parameters according to active view. | Meter Left/Right chooses stereo pan side; in Auto meter mode encoders do not function. Flip moves supported encoder controls to faders. | An 11-LED ring per encoder shows assigned value; see §6. | 44–45, 94, 97 |
| Encoder LED rings (×8) | 11-LED feedback ring | Displays assigned parameter value. | Ring meaning follows current view/parameter. | Discrete/stepped values use a single LED; expanding series represents values such as send level, gain, or filter bandwidth. LEDs update as encoder is turned. | 44, 94, 97 |
| Meter switch; Left / Right / Auto LEDs | Switch + three mode indicators | Selects meter/ring mode and stereo pan side. | **Left** = mono/left meter and left pan; **Right** = right meter and right pan; **Auto** = automation-mode meter and disables encoders. | Selected mode LED lit. In Left/Right, five-segment channel meters scale 0, −3, −6, −12, −42 dBFS. | 44–45 |
| Channel Meter LEDs (×8, 5 segments each) | LED meters / automation indicators | Track-level display in Left/Right mode; in Auto, indicate that track's automation mode. | Auto mode uses labels Wrt/Tch/Lch/Rd. | Level segments; or the segment marked for the track's active automation mode. | 44–45 |
| Channel Select (×8) | Multi-state switch | Selects a track or, by view, opens/selects edits, assignments, plug-ins, sends, or memory locations. | Shift adds range; Cmd/Ctrl toggles noncontiguous selection; Opt/Alt (All) selects/deselects all. Hold 2 seconds to enter path assignment. Double-press in Pan View opens track-name dialog. | Lit state depends on view/selection; flashes for assign/record-arm states; follows track record-arm state. | 43–44, 95–107, 114–16 |
| Solo (×8) | Switch / status LED | Solo/mute behavior for track; follows Pro Tools solo-latch preference. | In Send Flip it remains track-output solo control. | Lit for soloed track; other tracks' Mute switches flash while a track is soloed. | 43, 111 |
| Mute (×8) | Switch / status LED | Mutes track; in Send Flip controls send mute instead. | Cmd/Ctrl+Channel Select in Send View also toggles a send mute. | Lit continuously for a muted track; send names become uppercase when send muted. | 43, 107, 111 |
| Rec Arm | Switch / mode indicator | Enters/exits Record Arming mode; Channel Select arms/disarms tracks. | Press again or **ESC** exits. | Flashes; LCD top row says **“Record Arm”**. Armed channel Select flashes while stopped/not recording and is solid during recording. | 45, 108 |
| Master Faders (`Mstr Faders`) | Switch / mode indicator | Banks all Master Fader tracks to the right side of the surface. | Press again returns to the previous view. **The guide does not describe moving every fader to minimum or restoring previous fader positions.** | Flashes while active; in Pan View, Master Fader levels appear in LCD. | 46, 111–12 |
| Flip | Switch / mode indicator | Transfers eligible rotary-encoder controls to corresponding faders. | Press again exits. Not available in Pan View. Send, plug-in and Channel Pan/Send views have view-specific assignments (§5). | Flashes while enabled; LCD and encoder/fader roles change by view. | 46, 110–11 |
| Default | Switch | With Channel Select, resets that channel fader or fader-mapped plug-in parameter to default. | Add **Opt/Alt (All)** to reset all channel faders/parameters. | Resulting parameter/fader returns to its Pro Tools default; no separate LED code specified. | 46, 109, 115–16 |
| Input | Switch | Toggles Auto Input and Input Only Monitor for record-enabled tracks. | Pro Tools monitoring preference governs mode details. | No specific feedback described. | 46 |
| Console Pan / Send / Insert | Three view switches | Global view of pan, a send slot, or an insert slot across the bank. Pan is Home View when session first opens. | Pan/Send position selection via paired slot keys; Insert enters global plug-in/insert view. | Active Console View switch lit; LCD top row gives view/slot and counter. | 47–48, 94–96 |
| Insert/Send Position A/F, B/G, C/H, D/I, E/J | Five dual-function switches | Select one of five insert/send positions, with each switch toggling between its paired slots (A↔F … E↔J). | In Send/Insert View repeated press changes between the paired slot numbers. | LCD shows slot/assignment names. | 47–48, 95–96 |
| Channel View EQ / Dynamics / Insert / Pan/Send | Four view switches | Focus on a selected track's EQ, dynamics, inserts, or pan/sends. | Hold EQ/Dynamics/Insert and repeatedly press the selected track's Channel Select to cycle plug-ins/inserts. | Active view lit (selecting state may flash); eligible tracks' Channel Select switches light; LCD top row prompts “Select …” and bottom shows track names. | 49, 97–100 |
| Page Left / Page Right | Two switches | Page through plug-in parameters, sends/inserts, or Memory Locations. | Left/right pages expose A–E vs F–J for inserts/sends in Channel View. | Flashes when another page is available. | 49, 97–100, 110 |
| Plug-in Master Bypass | Switch | Bypasses a selected plug-in or all plug-ins on a channel, depending on view. | In a mixed bypass state, first press sets all bypassed; press again sets all active. Hardware I/O inserts cannot be bypassed. | Bypassed insert name is uppercase; no separate state LED behavior specified. | 49, 96, 99 |
| ESC (Escape/Cancel) | Switch | Cancels certain surface operations and many Pro Tools dialogs; exits Record Arm mode. | Cancels path assignments; in Utility exits test; in MIDI edit/recal/rename cancels. | Flashes when an available cancel action is offered. | 49, 105–8, 145–47 |
| RTZ | Transport switch | Return playback cursor to session start. | MIDI mode default is MMC RTZ unassigned per factory table. | No particular LED feedback specified. | 50, 127–40 |
| REW / FFW | Transport switches | Rewind / fast-forward from current cursor. | MIDI mode default MMC RW/FF. | No particular LED feedback specified. | 50, 127–40 |
| STOP / PLAY / RECORD | Transport switches | Stop; begin playback; Record arms Pro Tools, then Play initiates recording on record-enabled tracks. | No hold-Play+Record gesture is specified. MIDI defaults are MMC ST/PL/RC. | Track Select is flashing while armed and stopped, solid while Pro Tools is recording. | 50, 108, 127–40 |
| Loop Play / Loop Rec / QuickPunch | Three transport-mode switches | Toggle Loop Playback, Loop Record, and QuickPunch modes. | None specified. | No specific LED pattern described in the cited section. | 52 |
| Jog/Shuttle wheel: outer Shuttle | Concentric wheel | Variable-speed forward/reverse playback; full clockwise/counterclockwise is fastest. | Release returns shuttle ring to center. | Position determines speed/direction; no numeric LCD feedback described. | 51, 109 |
| Jog/Shuttle wheel: inner Jog | Concentric wheel | Moves session transport/cursor forward/backward. | Hold Nudge to scroll tracks; hold Nudge to zoom according to Zoom workflow; see §4. | No numeric feedback in normal mode specified. | 51, 109, 111 |
| Bank / Nudge / Zoom | Three mode switches | Define Arrow-key function: bank 8 tracks, nudge one track, or zoom Edit window. | Cmd/Ctrl+Left/Right scrolls Edit pane; hold Nudge plus jog for continuous track scroll; Shift+Opt/Alt+Nudge plus jog for vertical zoom. | Selected mode switch lit. | 52, 108–11 |
| Arrow keys (Up/Down/Left/Right) | Four navigation switches | Navigate/edit based on Bank/Nudge/Zoom mode. | Also move/edit numerical fields, track selections, scroll pages, or set selection start/end while playing. | No special LED feedback specified. | 51–52, 108–9, 113–16 |
| Plug-in / Mix / Edit (Windows) | Three window switches | Open/close currently selected plug-in, Mix, or Edit window. | Plug-in opens/closes focused plug-in. | No specific LED feedback specified. | 52 |
| Mem Loc | Switch / mode indicator | Displays up to eight Memory Locations and recalls one with corresponding Channel Select. | Shift+Mem Loc opens/closes Memory Location window; Enter creates a Memory Location; Page keys reveal more. | Flashes in Memory Location mode; Page keys flash if more locations are available. | 52, 110 |
| Save | Switch | Save in Pro Tools; press twice for File > Save. | No hold sequence specified. | No specific LED feedback described. | 53 |
| Undo | Switch | Undo Pro Tools operation. | Shift+Command/Ctrl+Undo redoes. | No specific LED feedback described. | 53, 110, 116 |
| Enter (OK) | Switch | Equivalent to Return/Enter; confirms dialogs and can create Memory Locations. | Press once at desired location to open/create; press again to save, Undo cancels. | No dedicated feedback described. | 53, 110 |
| Utility | Switch | Enter hardware diagnostics when Pro Tools is closed. | Flashing Utility exits after leaving a test. | Flashes when active; see §9. | 53, 145–50 |
| Fader Mute | Switch | Temporarily disables fader motor movement. | Press again to re-enable. | Flashes when enabled; motors park and do not react to touch/movement; automation/audio continue. | 43, 53, 112 |
| Focus | Switch | Toggles LCD between current plug-in view and previous 003 view (e.g. Console/Channel View). | Press again toggles back. | LCD view changes; no separate LED pattern stated. | 53 |
| MIDI Map A / MIDI Map B | Two mode switches | Enter MIDI mode with corresponding preset bank A or B. | Press lit switch to exit. | Selected switch lit. | 53, 117–19 |
| MIDI Edit | Switch | Enter/exit editing of selected MIDI map. | Changes require explicit save. | Flashes in edit mode. | 53, 121–22 |
| MIDI Recall | Switch | Recall/save/cancel a MIDI preset from flash. | In Recall, Encoder 1 scrolls; Page Right selects Recall; Dynamics selects Flash; Insert selects Default; Master Bypass confirms; ESC cancels. | Flashes in Recall mode. | 53, 119, 123–24 |
| Automation Write / Touch / Latch / Read / Off | Five switches | Set automation mode for one track, all selected tracks, or all tracks. | Hold mode switch + Channel Select = track; Opt/Alt (All)+mode = all; add Shift = selected tracks. | Each mode LED lights if any channel is in it; several may be lit. Off flashes if no track is Write/Touch/Latch and at least one is Off. | 54, 112, 116 |
| Suspend | Switch / mode indicator | Suspend automation globally; press again restores prior modes. | None. | Flashes while suspended. | 54, 112 |
| Shift (Add) | Modifier switch | Modifier equivalent to keyboard Shift; extend/add selection. | Used for many multi-select, redo, output-window, MIDI, and assignment gestures. | No special LED feedback specified. | 54–55 |
| Option/Alt (All) | Modifier switch | Apply action to all tracks. | With Shift applies to all selected tracks for automation; with Bank/Nudge/Zoom combinations affects dialogs. | No special LED feedback specified. | 54–55 |
| Ctrl/Win | Modifier switch | Temporarily disengages a control from group behavior; mirrors Control (Mac) / Windows key. | Opens/activates output windows with Channel Select. | No special LED feedback specified. | 54–55, 107 |
| Command/Ctrl | Modifier switch | Fine-adjusts controls/automation breakpoints; mirrors Command (Mac) / Control (Windows). | Toggles noncontiguous selection, bypasses/mutes/assigns paths, and sets persistent display values. | No special LED feedback specified. | 54–55, 95–107 |
| Input Gain (Inputs 1–4) | Four rotary knobs | Adjusts preamp gain (+15 to +60 dB). | Phantom power is switched in pairs at the rear panel; not a top-panel control. | No knob ring/display feedback stated. | 55 |
| Mic/DI (Inputs 1–4) | Four switches / LEDs | Toggle each input between Mic (unlit) and DI (lit). | Only use Mic with XLR connected; guide warns an unconnected engaged Mic can add low-level noise. | Lit = DI; unlit = Mic; rapid blink = input clipping. | 55 |
| HPF (Inputs 1–4) | Four switches / LEDs | Enable 75-Hz, 12-dB/octave high-pass filter per input. | None. | LED lit when enabled. | 55 |
| Aux In to 7/8 | Switch | Routes Aux In pair to Pro Tools Inputs 7–8; when enabled disables Analog Inputs 7–8. | Combine with Aux In (to Monitor) to monitor pre-fader Aux In while recording it on 7/8; possible doubled signal if a 7/8-fed track is also sent to Main Monitor. | Lit when enabled. | 56 |
| 3/4-HP2 | Switch | Makes Headphone 2 output mirror Output pair 3–4. | Headphone 2 otherwise normally follows Pro Tools Outputs 1–2. | Lit when enabled. | 56 |
| Aux In (to Monitor) | Switch | Routes Aux In pair directly to Main Monitor and headphone outputs. | With Aux In to 7/8, simultaneous monitor and record route as above. | No specific LED behavior described. | 56 |
| Alt CR | Switch | Mutes Main Monitor and routes signal to Alt Monitor output. | None. | No specific LED behavior described. | 56 |
| Mono | Switch | Temporarily combines Output 1–2 in Main/Alt Monitor and headphone outputs for phase checks. | Headphones follow Mono. | No specific LED behavior described. | 56 |
| Monitor Mute | Switch | Mutes Main and Alt Monitor outputs only. | Does not mute headphones; automatically engaged at power-up. | Lit when muted / Standby. | 37, 56 |
| Monitor Level | Rotary knob | Controls Main and Alt Monitor output volume (mirror Analog Outputs 1–2). | None. | No display/LED feedback described. | 56 |
| Headphone 1 / Headphone 2 Level | Two rotary knobs | Independently control headphone outputs. | HP2 may mirror 3–4; both headphones include Aux In when monitor routing enabled; headphone outputs ignore Monitor Mute. | No display/LED feedback described. | 56 |
| Headphone output jacks | Two 1/4-in stereo outputs | Physical audio output, not a software control. | Output routing follows HP2/Aux In/Mono rules above. | No feedback specified. | 56 |
| Input Level (Monitor section) | Control identified in panel diagram | The diagram labels an Input Level control; the prose separately describes a Monitor Level Control for Main/Alt Monitor volume. The guide does not reconcile the labels. | Do not assume the diagram label and prose refer to the same knob. | Not specified for the Input Level label. | 56 |

## 4. Compound gestures and timing rules

1. **Start recording:** arm tracks using **Rec Arm** and Channel Select; then press **Play** to begin recording. The operator recalled holding Play and then pressing Record; this guide instead says Record arms Pro Tools and pressing Play initiates recording on record-enabled tracks, and does not document that hold-and-press gesture (Guide pp. 50, 108).
2. **Rec Arm entry/exit:** press Rec Arm to enter (flashes; LCD says “Record Arm”); press again or ESC to leave. Existing armed tracks remain armed. Channel Select flashes when armed and stopped/not recording, solid while recording (pp. 45, 108).
3. **Master Faders:** press **Mstr Faders** to bank Master Faders right; press again to return to previous view. The operator recalled that all faders go to minimum and then return. The guide says only that Master Fader tracks are banked to the right and the second press returns to the previous view; it does not describe all-fader minimum/restore (pp. 46, 111–12).
4. **Flip:** press once to move eligible rotary assignments to faders; press again to return. It is unavailable in Pan View (pp. 46, 110–11).
5. **Send Flip:** in Console Send View, faders control send level, encoders send pan; Mute controls send mute, Solo still track output solo, Select toggles send pre/post. For stereo sends, Meter Left/Right selects pan side (p. 111).
6. **Channel Pan/Send Flip:** first fader strip/encoder continues track pan; faders 3–7 control send levels and encoders 3–7 send pan; Select toggles pre/post (p. 111).
7. **Plug-in Flip:** in Channel View or Console Insert View, faders replace rotary controls for plug-in parameters (pp. 46, 111).
8. **Fader Mute:** press to flash and disengage motors; faders park and ignore touch/movement. Automation playback and audio levels are unaffected; press again to re-enable (pp. 43, 53, 112).
9. **Bank vs Nudge:** Bank+Left/Right moves by eight tracks; Nudge+Left/Right moves one track. Hold Nudge and rotate inner Jog for continuous one-track scrolling (pp. 52, 111–12).
10. **Jog vs Shuttle:** outer Shuttle changes variable transport speed/direction and springs to center on release; inner Jog moves cursor/transport. During wheel takeover keyboard/mouse and most controls are unavailable (faders still usable); transport switches disable the wheel; normal control returns a few seconds after last wheel input (pp. 51, 109).
11. **Zoom with jog:** hold Nudge + rotate Jog for continuous horizontal zoom; hold Shift+Opt/Alt+Nudge + Jog for vertical zoom (p. 108).
12. **Select tracks:** Shift+Select adds a contiguous range; Cmd/Ctrl+Select toggles noncontiguous tracks; Opt/Alt+Select selects/deselects all; double-press Select in Pan opens the name/comments dialog (pp. 95, 113–14).
13. **Path assignment:** hold a Channel Select for two seconds to enter input/output/send/insert assignment. Encoder browses; flashing Select accepts; Cmd/Ctrl+Select changes/backs up menu level; ESC cancels. Opt/Alt+any flashing Select saves multiple assignments (pp. 104–7).
14. **Automation:** mode+Select sets one track; Opt/Alt+mode sets all tracks; Opt/Alt+Shift+mode sets all selected tracks; Suspend toggles all automation off/on while retaining previous modes (pp. 112, 116).
15. **Display:** Display+Select temporarily exposes full name; hold Display temporarily shows values; Cmd/Ctrl+Display makes values the default; press flashing Display to restore name defaults (pp. 100–101).
16. **Memory Locations:** Enter at target position opens creation dialog; Enter confirms or Undo cancels. Mem Loc flashes while recalling; Page keys page through results; Select recalls; Mem Loc or a view key returns without recall (p. 110).
17. **Save/Undo:** press Save twice to save; Shift+Cmd/Ctrl+Undo redoes (pp. 53, 110).
18. **Plug-in bypass:** Cmd/Ctrl+Select in Console Insert View bypasses that plug-in. In Channel Insert View choose plug-in then Master Bypass; first press in mixed state bypasses all, second un-bypasses all (pp. 96, 99).
19. **MIDI mode/preset page:** press an unlit A/B map key to enter; Bank switches between each preset's page 1/page 2; press lit A/B to exit. Unsaved map changes prompt for saving (pp. 118–19, 123).
20. **Utility exit/test timing:** ESC or Display exits a running test; flashing Utility exits Utility. LED test exits on any switch; automated fader test exits on any switch (pp. 145–48).

**Master Fader recollection vs. guide / inference:** The guide documents only that Master Fader tracks bank to the right and a second press returns to the previous view (Guide pp. 46, 111–12). If a session has no Master Fader tracks, a reasonable host-side inference is that the banked strips have no track assignment; a surface implementation that parks unassigned motor faders at minimum could therefore move them there, then restore the previous bank/fader targets on return. Neither the empty-bank condition nor the minimum/restore motor motion is stated by the guide, so this is a labeled implementation inference—not a documented console behavior or a verified observation.

## 5. Stateful Pro Tools features

| Feature | States and transitions | Surface feedback / caveats | Guide page |
|---|---|---|---|
| Console View | Pan (Home/default) ↔ Send ↔ Insert. Slot keys A/F … E/J toggle paired send/insert positions. | Active view switch lit. Pan: encoder pan, fader volume; Send: encoder send level; Insert: assignment names, then select plug-in for parameter edit. | 47–48, 94–96 |
| Channel View | EQ / Dynamics / Insert / Pan/Send focus; select a lit track, then page/select items. View key lit; press a different view key to change focus. | Select switches illuminate on tracks with applicable EQ/dynamics/insert/send. LCD top row prompts selection; page keys flash if further pages. | 49, 97–100 |
| Flip | Off ↔ On via Flip. Pan View disallows it; Send, Plug-in, and Channel Pan/Send have distinct mappings. | Flip flashes; see gestures 4–7. | 46, 110–11 |
| Master Faders | Normal bank ↔ Master Fader bank via Mstr Faders. | Switch flashes while Master Faders are banked to the right; second press returns to previous view. | 46, 111–12 |
| Automation mode | Per-track mode is Off, Read, Touch, Latch, or Write; also all-selected/all-track targeting. | Mode LEDs light for any tracks in that mode; multiple modes may be lit. Meter Auto displays per-track mode. The guide defers detailed automation write/touch/latch mechanics to the Pro Tools Reference Guide. | 44–45, 54, 112 |
| Automation Suspend | Normal ↔ globally suspended, press Suspend to toggle. | Suspend flashes while on; second press restores prior modes. | 54, 112 |
| Fader motor mute | Motor-follow ↔ parked/disengaged, via Fader Mute. | Flashes when muted; no automation/audio change. | 43, 53, 112 |
| Focus | Current plug-in LCD ↔ previous surface view, via Focus. | LCD swaps views; independent of plug-in's Pro Tools window. | 53 |
| Record Arm | Normal view ↔ record-arm selection mode. | Rec Arm flashes; “Record Arm”; Channel Select armed-state LEDs as in gesture 2. | 45, 108 |
| Memory Location | Normal view ↔ list/pages ↔ recall/cancel. | Mem Loc flashes; page arrows signal more locations. | 110 |
| MIDI mode | Pro Tools/Standby/Third-Party ↔ MIDI A/B overlay; A/B choose bank; each preset has page 1/2; press active A/B to exit. | A/B LED lit; Bank LED off/on for page 1/2. | 38, 117–19 |
| MIDI Edit/Recall | Edit toggles edit view; Recall opens preset Recall/Save/Cancel/Default menu. | Edit/Recall flashes; controls are repurposed as shown in §8. | 119–24 |
| Utility | Pro Tools closed → Utility menu → Version/Test menus → exit. | Utility flashes; Channel View switches flash as context choices. Utility is not available while Pro Tools is running. | 145–50 |
| Encoder assignment | Encoder role follows Console/Channel view, slot, selected track/plugin, Meter Left/Right, and Flip state. | Ring semantics change with parameter data type. No universal fixed encoder-to-parameter assignment is documented. | 44, 48, 94–100 |

## 6. Encoder LED-ring modes

The guide specifies an **11-LED ring** around each rotary encoder (Guide p. 44). Its shape encodes data type, not a single universal “value arc”:

| Assignment | Ring behavior stated in guide | Context |
|---|---|---|
| Pan position | A single LED indicates a discrete/stepped position; in stereo contexts Left/Right Meter mode selects which pan value the encoder edits/displays. | Console Pan and Channel Pan/Send; Flip send-pan. (pp. 44–45, 48, 94–95, 100, 111) |
| Send level / gain | Expanding series of LEDs indicates level-like values. | Console Send; selected Channel View sends; Flip send level. (pp. 44, 48, 95, 99–101, 111) |
| Plug-in parameter / filter bandwidth | Ring reflects value; discrete/stepped controls may use one LED, ranges such as filter bandwidth use an expanding series. | EQ/Dynamics/Insert plug-in controls; parameter page changes with plug-in map. (pp. 44, 97–99) |
| Insert control level | Ring indicates insert control level where that control is assigned; no single standard scale specified. | Console/Channel Insert. (pp. 94, 97) |
| MIDI mode | Encoders are mappable continuous controls; map range is configurable 0–127, but the guide does not give a single universal ring rendering for MIDI output. | MIDI map; do not assume Pro Tools ring rules apply. (pp. 120–22) |

The guide says the rings update as the encoder is turned. It does not specify color, directionality, quantization curves, calibration, or wire values; these are intentionally left open.

## 7. LCD and scribble-strip behavior

- With a session open, the large LCD allocates two rows of up to six characters per strip. In most views the top row carries view/mode on the left and Main Counter on the right; lower row carries names and view-specific values (Guide p. 40).
- Names longer than six characters are abbreviated. Display+Select temporarily shows a full track/parameter name on the top row (Guide pp. 40–41, 100).
- Fader/encoder movement temporarily shows the changed value in the lower row, then returns to the default name display. Display can temporarily or persistently change lower-row names to settings (Guide pp. 40–41, 100–101).
- Default names: track/control names. Hold Display for temporary values; Cmd/Ctrl+Display makes settings the default and Display flashes; pressing the flashing Display restores names (Guide pp. 41, 100–101).
- Pan View displays track names; Send View displays the chosen send names; Insert View displays chosen insert names. Plug-in controls appear across strips after selecting a plug-in (Guide pp. 48, 95–96).
- Channel View selection prompts include “Select EQ,” “Select Dynamics,” “Select Insert,” and “Select Pan Send A–E”; bottom row shows track names until a track is chosen (Guide p. 49).
- Muted send/insert names are uppercase; inactive track/send/insert names are prefixed with `@` (Guide p. 41). Bypassed plug-in names are uppercase (Guide pp. 96, 99).
- Memory Location mode shows first eight locations on bottom row; more pages use Page Left/Right (Guide p. 110).
- Record Arm mode suppresses normal fader-value updates and pan encoder edits; LCD top row says “Record Arm” (Guide p. 45).
- Utility/MIDI edit screens repurpose the same display; exact layouts are described in §§8–9 (Guide pp. 119–22, 145–47).

## 8. MIDI mode: maps, messages, edit/recall/save

### Operating model and assignment rules

MIDI mode makes faders, encoders, up to 45 switches, and the footswitch assignable. A control can send a MIDI CC on channel 1–16, with configurable low/high values and optional custom name. Switches can be Momentary or Latch; switch assignments may instead be MMC Rewind, Fast Forward, Stop, Play, or Record. Mic/DI, Monitor, Miscellaneous, Automation, and Modifier controls are not MIDI-mappable; Mic/DI and Monitor continue to work for audio in MIDI mode (Guide pp. 117–22).

Assignable switch labels in the guide include Channel Mute/Solo, Channel View switches, Console View switches, Rec Arm, Arrow keys, Transport controls, and footswitch. The Channel View switches also navigate/select/save maps. MIDI transport controls default to MMC; the factory table can instead map any switch to CC (Guide pp. 120–21).

### Presets and pages

Banks A and B each contain four presets (A1–A4, B1–B4), each with two pages of control assignments. Factory presets in both banks: **Standard MIDI Map** (preset 1), **003 Map** (preset 2), **Strike Map** (preset 3), and **Uninitialized Preset** (preset 4). Uninitialized has all mappable controls unassigned. Bank switches preset page 1/2; Bank LED off/on indicates page (Guide pp. 117–18, 124).

### Factory map summary

The following summarizes printed Tables 13–15; each table's low/high range is generally 0–127 for CC controls, while MMC has no CC value. The complete default tables span Guide pp. 125–143. A custom map overrides these defaults.

| Factory preset | Default mappings (all MIDI channels, CC, mode, or named assignment) | Guide pages |
|---|---|---|
| Standard A1/B1, page 1 | Encoders 1–8: CC10, channels 1–8; Faders 1–8: CC7, channels 1–8. Solo 1–8: CC15, channels 1–8; Mute 1–8: CC14, channels 1–8. REW/FF/STOP/PLAY/RECORD are MMC; RTZ is NoAsgn. Navigation Up/Down/Left/Right: CC102–105 ch.1; Rec Arm CC106; Pan/Send/Insert CC107–109; slot keys A/F–E/J CC110–114; footswitch CC11 ch.8. EQ/Dynamics/Insert/PanSend and Page switches use CC122–127, names Local, AllOff, OmniOn, OmniOff, MonoOn, PolyOn; Master Bypass and ESC are unassigned. Switches are generally Latch; transport MMC is Momentary. | 125–27 |
| Standard A1/B1, page 2 | Second bank of corresponding controls (Select/Solo/Mute/Encoder/Fader 9–16); repeated per-strip controls map to MIDI channels 1–8 and same CC families. Transport remains MMC, RTZ unassigned; navigation/view/slot mappings repeat. Footswitch CC11 ch.8. | 128–30 |
| 003 A2/B2, page 1 | Encoders 1–8: CC46–53 ch.1; Faders 1–8: CC16–23 ch.1. Solo 1–8: CC62–69 ch.1; Mute 1–8: CC78–85 ch.1. Transport MMC; RTZ CC115; navigation CC102–105; Rec Arm CC106; Pan/Send/Insert CC107–109; slot keys CC110–114; footswitch CC94. View/page CC122–127; Master Bypass CC118, ESC CC119. | 131–33 |
| 003 A2/B2, page 2 | Encoders/Faders/Select/Solo/Mute 9–16 assigned analogously; transport/MMC, RTZ, navigation, Rec Arm, view/slot and footswitch mappings repeat page-1 conventions. | 134–36 |
| Strike A3/B3, pages 1–2 | Purpose-built Strike map on MIDI channel 2. Faders/encoders control named Strike parameters (e.g. Pan 1–16, Vol 1–8, Overhd/Room/TkBack/Master, widths/drive/close mic); switches map named kit/instrument controls. Transport is MMC, several navigation/mode controls are unassigned. Consult printed Table 15 for each exact controller/CC and page-specific assignment; it is not a generic Pro Tools map. | 137–43 |
| A4/B4 | Uninitialized; all assignable controls No Assign. | 124 |

**Editing:** MIDI Edit flashes; Encoder 1 selects control or touching a fader/switch selects it (encoders are selected only by turning Encoder 1). Encoders 3/4 set channel/CC; 5/6 set low/high; 7 sets switch Latch/Momentary; Encoder 8 opens name editing. Values: channel 1–16, CC 0–127; turning below 0 selects No Assign; switches beyond 127 select MMC transport. Naming is character-by-character; Master Bypass accepts and ESC cancels. Exit MIDI Edit by pressing flashing MIDI Edit (Guide pp. 121–22).

**Recall/save/factory default:** MIDI Recall flashes and LCD shows preset number/name plus Recall/Save/Cancel commands. Encoder 1 scrolls presets; Page Right selects Recall, Dynamics selects Flash, Master Bypass confirms/OK, ESC cancels. Insert selects Default, then Master Bypass confirms overwrite; ESC cancels. Save is explicit—edited maps are not automatically written. Save via Recall→Save; modified preset is marked `**SAVE**`. Presets can be named up to 28 characters; names and assignments must be saved (Guide pp. 119, 123–24).

## 9. Utility mode diagnostics

Utility is entered only after quitting Pro Tools. Utility flashes; choose **Version** with flashing EQ or **Test** with flashing Insert. Display Mode returns one menu level; ESC or Display Mode exits a running test; flashing Utility exits Utility (Guide pp. 145–46).

| Test | Entry/action | What it exercises and expected feedback | Exit | Page |
|---|---|---|---|---|
| Version | Utility → flashing EQ | LCD shows firmware/software version data and component statistics. | Display Mode returns. | 146 |
| LCD Display | Test → flashing Dynamics | Automatically scrolls character sets across LCD; hold any switch except Display Mode to stop and inspect a damaged area. | Display Mode returns; ESC/Display exits. | 146 |
| LEDs—all on | Test → LED menu (Insert) → Dynamics | Turns all LEDs on simultaneously. | Any switch. | 146 |
| LEDs—cycle | Test → LED menu → Insert | Cycles through LEDs. | Any switch. | 146 |
| Switch | Test → flashing Pan/Send | Press top-panel switches; LCD reports switch name, region, and number. | Display Mode. | 147 |
| Encoder/Jog/Shuttle | Test → flashing Page Left | Rotate each encoder or Jog/Shuttle; LCD displays encoder value. | Display Mode. | 147 |
| Automated fader Triang/Sine/Step | Test → Page Right (Fader) → choose pattern | Faders move automatically in triangular, sine, or step patterns; used for resolution/mechanical checks. Do not touch. | Any switch. | 147 |
| Fader group | Test → Page Right (Fader) → Page Left | Touch/move each fader; other seven follow. LCD displays each fader's resolution as master/slave performance is compared. | Display Mode. | 148 |
| Fader touch | Test → Page Right (Fader) → Page Right | Tests touch sensitivity; LCD indicates when a fader is touched and its currently recognized frequency, updated in real time. | Display Mode. | 148 |
| Vegas | Test → Page Right | Randomly lights every switch, meter, and display and runs faders in sine-wave mode. | Any switch. | 148 |
| MIDI loopback | Cable MIDI In→Out 1 or Out 2; Test page 2 → Dynamics → EQ | Tests each MIDI output through MIDI In; LCD says Pass/Fail on received data. Use a standard 5-pin MIDI cable. | Display. | 149 |
| Audio loopback/routing | Test page 2 → Channel View switch for selected test | Tests internal analog/digital loopback, generated 440-Hz sine output (0 to −42 dB adjustable with Encoder 2), S/PDIF input/output pairs and all-pair routes, simultaneous S/PDIF loop, and ADAT optical loop. All tests run at 44.1 kHz; source/cabling/clock must be valid. | Display. | 149–50 |

Audio route labels are **Intl**, **Sgnl**, **SpIn 1/2, 3/4, 5/6, 7/8, All**, **SpOt 1/2, 3/4, 5/6, 7/8, All**, **SpAg**, and **Adat**. Their paths are described on Guide p. 150: internal analog/digital input-to-corresponding-output loop; generated tone; S/PDIF RCA input to analog output pairs/all; analog input pairs/all to S/PDIF RCA outputs; bidirectional S/PDIF-to-analog 1/2; and bidirectional ADAT optical-to-analog 1–8, respectively.

## 10. Faders, automation and feedback ownership

- **Motor follow:** 100-mm servo faders follow automation during playback/record when track mode is Read or a writing mode and not Off (Guide pp. 42–43, 112).
- **Touch sensitivity:** faders are touch-sensitive; Utility has a touch test (Guide pp. 42, 148). The guide does not specify exact touch-onset timing or how host automation capture is encoded.
- **Fader Mute:** parks motors and disengages faders from reading/touch response while automation continues to control audio (Guide pp. 43, 53, 112).
- **Master Faders:** banked to right; Pan View LCD shows their levels. No documented min/restore-position gesture (Guide pp. 46, 111–12).
- **Flip:** assigns supported encoder parameters to faders for touch-oriented edit/automation. Send/plug-in/pan-send assignments are detailed in §4 (Guide pp. 46, 110–11).
- **Automation:** Write/Touch/Latch/Read/Off states can be set per track or group; Suspend is global. Guide does not specify detailed Write/Touch/Latch capture/release timing, so implement those semantics from Pro Tools behavior rather than inventing console-specific timing (Guide pp. 54, 112, 116).

## 11. Reconstruction implications

### Guide-stated behavior

- The console presents mode-specific state, per-channel assignments, names, values, LED/meter modes, motorized faders, and context-sensitive switch meanings (Guide pp. 37–56, 94–112).
- Pro Tools mode mirrors the host; channel-bank membership, assignment views, session counter, automation state, plug-in parameter pages, track names, and output windows are host/session concepts (Guide pp. 37, 40, 43–49, 94–112).
- MIDI mode provides configurable CC/MMC maps and persistent named presets (Guide pp. 117–43); Utility mode contains local diagnostics (Guide pp. 145–50).
- The guide does **not** document a FireWire packet format, command IDs, event encoding, LED wire values, ring-bit ordering, fader units, update cadence, acknowledgments, or stream-start protocol.

### Inferences for a modern implementation

1. **Host/app logic (highest priority):** own the DAW/session model and translate surface input into track selection, banking, transport, automation, routing, parameter edits, output windows, memory locations, and plug-in focus. Maintain a distinct Console/Channel View state machine, including global slot selection and per-channel focus.
2. **Host feedback composition:** synthesize LCD strings, temporary value overlays, track/activity labels, meter modes, rings, Solo/Mute/Select and automation LEDs from authoritative host state. Implement the documented flash/steady/off semantics; do not infer unspecified blink rates.
3. **Fader feedback/control:** send motor targets from host fader/automation values; consume touch and position separately; gate motor-follow when Fader Mute is active while leaving audio automation intact. This decomposition is an implementation inference from the stated behavior, not a recovered protocol.
4. **Assignment model:** map eight physical strips to a changing bank; keep Master Fader banking, Flip, stereo pan-side, plug-in pages and send slots orthogonal so each can compose as described.
5. **Device-side/local behavior:** preserve Standby/offline status, monitor mute at power-up, local Mic/DI/HPF and monitor controls, and Utility self-tests even without a DAW session where the guide says they remain available.
6. **MIDI subsystem:** implement eight presets × two pages, CC channel/range/name/switch mode, MMC options, recall/save/cancel/default flows, and exact factory presets only where required. Do not treat utility/mic/monitor/modifier controls as mappable.
7. **Protocol boundary:** derive transport/event bytes from separate authenticated protocol research. This guide alone cannot justify any wire-level encoding or claim that a host-emulated state exactly matches device firmware.

### Ambiguities / non-claims

- The Monitor-section diagram labels **Input Level**, while the prose describes a **Monitor Level Control** for Main/Alt Monitor volume; the guide does not reconcile whether these names identify the same control (Guide p. 56).
- It does not define a separate LCD/LED indication for “FireWire audio stream absent”; it defines Standby “003 Offline” and the 1394 host-communication LED (pp. 37–41).
- Exact fader touch thresholds, ring colors/bit patterns, display refresh timing, motor park value, and LED blink periods are absent.
- Specific Touch/Latch/Write automation behavior is referred to Pro Tools documentation, not fully specified here (Guide pp. 54, 112).
- Factory Strike mappings are device-specific; use the full printed Table 15 (Guide pp. 137–43) rather than treating a summarized parameter family as a complete substitute.
