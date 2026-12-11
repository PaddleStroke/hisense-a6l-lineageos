# E-ink display stack review, 11 December 2026

Scope: read-only review of the rear e-ink path of the Hisense A6L port (LineageOS 24, Linux 7.2.3). Nothing was
built, flashed, or changed; the phone, adb and the laptop were not contacted. Measurements come from logs already saved
in the repository (6 October to 24 November). Web sources are listed in section 4. Guesses are marked **GUESS**.

Paths are relative to `C:\Users\Pierre\Desktop\A6L` unless absolute.

---

## 0. The plain answer

For this panel (E Ink ED058TC7, 720x1440) and this controller (a software timing controller on the SDM660 CPU feeding a
plain 85 Hz video link), **the gap to the "smooth" devices is mostly algorithm, not hardware**.

- The hardware sets three things no software can change: the 85 Hz scan (11.76 ms per drive frame), the length of each
  waveform table at the current temperature (decoded in this review: 10 frames for A2, 22 for DU, 24 for DU4, 38 for the
  16-grey modes at 24 degrees and above, longer when colder), and 16 grey levels.
- Within those limits the current stack reaches roughly **1.2 picture updates per second back-to-back** (0.78-0.87 s
  start to start, 0.63 s when frame generation happens to be short) and 0.72-1.0 s from "frame sent" to "shown"; the
  stock firmware reached 0.52-0.57 s, and the waveform itself allows 0.46 s. A further 0.2-0.5 s is spent before that on
  copying the front screen out of scan-out memory.
- The smooth devices do not have faster ink by more than a few tens of percent. They drive **each pixel on its own
  clock** (a new change starts within one scan period, while other pixels are still mid-waveform), use the short
  black/white tables for anything that moves, and repair quality afterwards. This phone drives the **whole picture as
  one unit with the 16-grey table**: every change waits for the previous 0.46 s to end, then takes another 0.46 s.
- This review decoded the panel's waveform file. That makes the per-pixel approach possible here with the vendor's own
  tables (no invented waveforms). The file's DU table is, for a black-to-white or white-to-black pixel, exactly the same
  pulse as the 16-grey table uses, only without 15 idle frames in front: 22 frames (259 ms) instead of 38 (447 ms) at
  24-27 degrees, 17 frames (200 ms) at 30-33 degrees.

What cannot be had on this panel: video-like motion in grey (a pixel can change grey level at most about 2.2 times per
second), more than 16 real grey levels, and full speed in the cold (at 15-18 degrees the same 16-grey update takes 66
frames = 0.78 s, at 0-3 degrees 131 frames = 1.54 s).

---

## 1. How the stack works today

### 1.1 Hardware chain

| Element | What it is | Evidence |
|---|---|---|
| Panel | E Ink **ED058TC7** (ED058TC7U2), 5.84 inch, **720 x 1440**, waveform file `320_R301_AFD521_ED058TC7U2_VB3300-EHA_TCL`, VCOM -2.40 V | `docs/eink-swtcon-abi-20260919.md:84-86`; string at offset 0x8c6 of `firmware/extracted/eink-spi-nor-20260920/epd-nor.bin`; `device/hisense/a6l/kernel/panels/panel-a6l-epd-dsi.c:46` |
| Waveform storage | Panel SPI NOR (Macronix MX25U4033E); first 0x70080 bytes used; the vendor copy `device/hisense/a6l/eink/proprietary/etc/epd-nor.bin` is byte-identical to the first 0x70080 bytes of the dump (checked with `cmp` in this review) | `docs/eink-swtcon-abi-20260919.md:84-86`, `device/hisense/a6l/eink/src/a6l_epdd.c:85-93` |
| Timing controller | **None in hardware.** The stock library `libtcon_eink.so` 2.2 computes every drive frame on the CPU (about 75 MB of static memory) | `docs/eink-swtcon-abi-20260919.md:24-36` |
| Link | DSI1, 2 lanes, RGB888, non-burst video, **384 x 725 at 85 Hz**, pixel clock 40.046 MHz (641 x 735 total) | `panel-a6l-epd-dsi.c:433-439`, `:486-497`; `docs/eink-swtcon-abi-20260919.md:108-114` |
| Bridge | Toshiba TC358767 (DSI to parallel), 25-entry register table from stock | `panel-a6l-epd-dsi.c:78-84` |
| Power | TI TPS65185: source/gate rails, VCOM, temperature sensor; 20 ms wait between rails and VCOM | `panel-a6l-epd-dsi.c:282-311`; `a6l_epdd.c:441-467` |

**Native frame rate: 85 Hz**, one drive frame every 11.76 ms. The waveform file itself says so (header byte "frame
rate" = 0x85, see 1.4). A drive frame is not a picture: it is one 11.76 ms voltage step. Each 4-byte video pixel carries
four e-ink pixels at 2 bits each in byte 0 (00 = no drive, 01 and 10 = the two polarities) and the gate/source strobes
in byte 1; each video line carries two panel lines (`docs/eink-swtcon-abi-20260919.md:88-114`). A picture change is a
sequence of 10 to 149 such frames.

### 1.2 From Android to the panel

1. **Source: a mirror, not an own surface.** `a6l_eink_mirror` polls the front LCD's DRM planes (GETFB2 + PRIME mmap),
   copies them out of write-combined scan-out memory in guarded chunks and composes them on the CPU
   (`device/hisense/a6l/eink/src/a6l_eink_mirror.c:431-604`). Poll interval 100 ms by default
   (`device/hisense/a6l/eink/a6l_eink.rc:35`, `--interval`).
2. **Colour to grey**: integer luma 77/150/29 (`a6l_eink_mirror.c:219`; scalar per-pixel loop in
   `device/hisense/a6l/eink/src/eink_logic.c:199-227`).
3. **Scaling**: fixed-point area filter 1080x2340 to 720x1440, `--fit stretch` (factor 1.5 across, 1.625 down, so the
   picture is squeezed 8 % vertically and no source pixel maps 1:1) with the tone curve folded in
   (`eink_logic.c:287-306`, `:354-396`; `a6l_eink_mirror.c:645-668`). Tone default 24,232,150 (`a6l_eink.rc:35`).
4. **Change detection**: 8x8 tiles plus exact pixel damage (`a6l_eink_mirror.c:669-687`); used to decide whether and in
   which mode to update, not to send less: the whole 720x1440 grey frame goes to the daemon each time
   (`a6l_eink_mirror.c:802-813`).
5. **Policy** (`eink_logic.c:26-75`, `:100-117`): default when no property is set is "stock"
   (`a6l_eink_mirror.c:1219`): every change is shown at once as one REGAL update of the newest capture (quiet 0 ms,
   minimum gap 0), with a forced whole-panel clean after 10 updates once the page has been still for 1.5 s
   (`eink_logic.c:40-50`, `:112`). Other modes exist: auto, quality, partial, fast (DU), fastest (A2).
6. **Daemon** `a6l_epdd` (`a6l_epdd.c`): quantises to 16 levels with a position-stable 8x8 Bayer matrix
   (`:162-183`, `:375-394`; Floyd-Steinberg is available at `:185-203` but not the default), reads the temperature
   (`:441-453`), asks the library for the frame count (`tc_decide`) and then for **all** frames of the update, copying
   each 1.11 MB frame into a private store (`generate()`, `:936-942`), switches the rails on, scans 10 idle frames
   ("lead"), then copies each stored frame into one of two DRM buffers and page-flips it, one per vblank
   (`drive_job()`, `:980-1033`, the loop is line 1011).
7. **Library**: whole-image interface only: one picture in, N drive frames out; it keeps the previous picture itself and
   drives only what the mode's rules say (`docs/eink-swtcon-abi-20260919.md:24-49`).

### 1.3 Library modes as used

Verified earlier in the emulator with the real waveform
(`firmware/extracted/eink-stock-analysis-20261006/README.md:158-168`) and now matched against the decoded file (1.4):

| Library mode | Behaviour | Frames at 24-27 degrees |
|---|---|---|
| 2 | GC16: every pixel driven, whole-panel flash | 39 |
| 0, 3, 4, 5 | REGAL: 16 greys, changed pixels plus neighbours, no flash; new content only appears from about frame 15 | 39 |
| 1 | DU: black/white only | 23 |
| above 5 | A2: black/white, under-driven, fastest | 10 |
| start-up clear | INIT | 87-149 by temperature |

Switching modes costs extra inside the library: 39, 62 or 79 frames (for example 79 frames = 0.93 s for the first GC16
after A2; `docs/eink-mirror-milestone-20260923.md:178-179`). This is why the fast modes bring little in everyday use.

### 1.4 The waveform file, decoded in this review

The NOR image holds a standard E Ink waveform file (the "WBF" layout that the open PineNote and Modos projects also
parse) starting at **offset 0x886**. Parsed read-only from
`firmware/extracted/eink-spi-nor-20260920/epd-nor.bin`; the helper scripts are temporary files
(`C:\Users\Pierre\AppData\Local\Temp\claude\23cc39695e060f99\f4c315f8-64ed-4295-b845-6c8e08591bac\scratchpad\wbf.py`
and
`C:\Users\Pierre\AppData\Local\Temp\claude\23cc39695e060f99\f4c315f8-64ed-4295-b845-6c8e08591bac\scratchpad\wbf2.py`),
not part of the repository.

Header: file size 292,613 bytes, serial 8258, lot 301, mode version 0x19, waveform version 0xd5.0x21, type 0x51,
**frame rate byte 0x85 (85 Hz)**, 5-bit pixel states, **8 modes, 14 temperature ranges** with boundaries
0, 3, 6, 9, 12, 15, 18, 21, 24, 27, 30, 33, 38, 43, 48 degrees. Mode table at file offset 0x8f0. The checksum was not
verified, and the bytes after the last table (0x47e27 to 0x47f8b) and the block at 0x70000 were not decoded.

Frames per mode and temperature range (table length; the library returns this or this plus one):

| Range (degrees) | 0-3 | 3-6 | 6-9 | 9-12 | 12-15 | 15-18 | 18-21 | 21-24 | 24-27 | 27-30 | 30-33 | 33-38 | 38-43 | 43-48 |
|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|
| 0 INIT | 149 | 133 | 117 | 103 | 89 | 159 | 135 | 111 | 99 | 87 | 79 | 71 | 63 | 59 |
| 1 DU | 73 | 65 | 57 | 50 | 43 | 37 | 31 | 25 | 22 | 19 | 17 | 15 | 13 | 12 |
| 2 GC16 | 131 | 116 | 102 | 90 | 77 | 66 | 55 | 46 | 38 | 38 | 38 | 38 | 38 | 38 |
| 3-5 GL16 / GLR16 / GLD16 | 131 | 116 | 102 | 90 | 77 | 66 | 55 | 46 | 38 | 38 | 38 | 38 | 38 | 38 |
| 6 A2 | 35 | 31 | 28 | 24 | 21 | 17 | 15 | 12 | 10 | 10 | 10 | 10 | 10 | 10 |
| 7 DU4 | 84 | 75 | 65 | 58 | 49 | 42 | 35 | 29 | 24 | 24 | 24 | 24 | 24 | 24 |

Cross-check against the phone's own logs (the decode was not fitted to these): REGAL at 23 degrees = 47 frames, at
24-33 degrees = 39 frames; INIT at 0 degrees = 149, at 27 degrees = 87 (frame counts by temperature extracted from
`firmware/extracted/round*-feedback-2026100*`, `audio-20261010`, `captures/battery-20261124/logcat-main.txt`). All
match the table.

Mode names are assigned from what each table does at 24-27 degrees:

- INIT: every pixel gets 84 drive frames, net zero.
- DU: only transitions that end in black or white are driven; black to white is 21 consecutive frames.
- GC16: every transition is driven, including "same grey to same grey" (that is the flash).
- GL16, GLR16, GLD16: **the three tables are identical in every temperature range** (same hash). White to white is not
  driven. Two extra states beside white exist (29 and 31): white to state 29 is a full 36-frame balanced flash, white to
  state 31 a 13-frame top-up. These are what the library's REGAL algorithm uses for the neighbours of changed pixels.
- A2: only black to white and white to black, 9 drive frames (under-driven: 9 frames instead of the 21 of DU).
- DU4: four destination levels (0, 10, 20, 30), no drive for unchanged pixels, 24 frames.

Three facts that matter for the proposals:

1. **Black to white in GL16 is 15 idle frames followed by the same 21-frame pulse that DU uses** (first drive frame 15,
   last 36; DU: 0 to 21). Same for white to black (16 to 37). The count is the same in every temperature range. For a
   black/white pixel, DU is GL16 without the wait.
2. Above 24 degrees the 16-grey tables stay at 38 frames while DU keeps shrinking (19, 17, 15, 13, 12).
3. Over any there-and-back pair of the 16 greys, GC16, GL16 and A2 sum to zero net drive frames (the tables are DC
   balanced as delivered). No code value 3 is used anywhere.

**Unused modes in the file**: DU4 is not reachable through any library mode number tested (0-8 map to INIT, DU, GC16,
REGAL, A2). There is no hidden faster table: A2 at 10 frames is the shortest in the file.

### 1.5 Temperature compensation

The daemon reads the TPS65185 sensor before each update and passes it to the library (clamped 0-50,
`a6l_epdd.c:441-453`, `:1035-1036`); the library picks the range. The read costs about 3 ms
(`docs/eink-investigation-20261002.md:657-665`). In the saved logs the sensor reads 22-33 degrees in use. The sensor is
on the power chip inside the phone, not on the glass, so a phone that has just come in from the cold with a warm
processor may select a table that is too short for the panel (**GUESS**: not measured).

### 1.6 Measured update rate and latency

All numbers below were recomputed in this review from saved logcat files (lines `update N stages ...`,
`... generated in N ms`, `epdd: OK shown ...`, `policy: ... capture=N ms resize=N ms`, `capture stages: ...`).

Per-stage times of one REGAL update (39 frames):

| Stage | Measured | Source |
|---|---|---|
| Capture of the front screen (3 planes) | copy 197-391 ms (median 283), compose 132-612 ms (median 168) | `firmware/extracted/eink-round8-20261008/phone/out-15/combo-*.logcat.txt`, n=76 |
| Capture (1 plane, GPU composition in e-ink mode) | copy 138-172 ms (median 157), compose 61-79 ms (median 69) | same, n=15 |
| Capture total as seen by the policy | 225-972 ms, median 439 | same, n=53 |
| Resize + tiles | 37-61 ms, median 47 | same |
| Daemon input (dither + pack) | 21-38 ms, median 28 | same, n=58 |
| Frame generation by the library | page changes 226-408 ms (median 312); small changes (lock clock) 97-254 ms (median 116-150) | same, n=52; `firmware/extracted/audio-20261010/live-s1/logcat.txt` n=41, `live-r3/logcat.txt` n=30 |
| Rails on | 55-72 ms, median 61 | all files |
| Lead (10 idle scans) | 107-120 ms when generation is already done; longer when it waits for generation | all files |
| Waveform scan-out | **460 ms** (39 frames, 24 degrees and above); **554 ms** (47 frames, 21-24 degrees) | all files; `captures/battery-20261124/logcat-main.txt` |
| Tail (rails held for a possible next update) | 8-13 ms before the reply | all files |

End to end:

| Quantity | Measured | Source |
|---|---|---|
| Frame sent to the daemon until "shown" | 720-1010 ms, median 860 (n=53) | round 15 combos, 8 October |
| Back-to-back updates with the rails kept up ("chained") | **778-873 ms start to start, median 837** (n=9); 625 and 637 ms (n=2, short generation); 861 and 873 ms (n=2) | `firmware/extracted/round4e-feedback-20261006/.../logcat.decoded.txt`; `round8-feedback-20261007/r8-logcat.txt`; `round7i-feedback-20261007/r7i-logcat.txt` |
| Back-to-back updates when the chain was missed | 1,144-2,265 ms, median 1,262 (n=17) | `round7i-feedback-20261007/r7i-logcat.txt` |
| Page swipe until the first e-ink page | 0.9-1.6 s | `firmware/extracted/eink-round8-20261008/README.md:120-249` |
| Stock firmware, filmed | 0.52-0.57 s start to start | `firmware/extracted/eink-stock-analysis-20261006/README.md`; `firmware/extracted/eink-round2-20261006/README.md:36-115` |

So today: about **1.2 updates per second at best** (chained), 0.8 per second when the chain is missed, against 2.18 per
second that a 39-frame waveform allows and about 1.8 that stock achieved.

What sets it, in order of size:

1. **The waveform itself, 460 ms**, because every update is a whole-picture 16-grey update (policy "stock").
2. **Generation is finished before scan-out starts.** In a chained update the "lead" is nothing but waiting for the
   library: median 331 ms (269-354, n=9, round 4e). The code says so: `a6l_epdd.c:1004-1008` scans idle frames until
   `job_done`. The library needs 2.6 to 9 ms per frame, less than the 11.76 ms the panel takes to consume one, so
   frames could be scanned while later ones are still being computed; stock does exactly that through its 5-slot ring
   (`docs/eink-swtcon-abi-20260919.md:38-49`).
3. **The chain is usually missed.** The rails are held for (tail - 1) / 85 = 224 ms after the last frame
   (`a6l_epdd.c:1015-1020`), but the next capture takes longer than that. Chained share: 9 of 14 in round 4e, then 2 of
   23, 4 of 31, 4 of 22 in the round 7 logs. Each miss pays rails off, rails on (61 ms) and lead (118 ms) again. Stock
   kept the rails up about 3 s after the last update.
4. **Capture**: 0.2-0.45 s to read the front screen out of uncached scan-out memory and compose it on the CPU, before
   the daemon is even asked.

Not measured: the cadence on the current rel3/rel4 images. Every mirror measurement in the repository dates from the
debug builds of 6-8 October; later logs only contain lock-clock updates. The e-ink sources carry later dates
(`a6l_epdd.c` 3 November), so the figures should be re-measured once before work starts.

### 1.7 Two side findings

- **Frame store is never freed.** `frames[n]` is allocated on first use and kept (`a6l_epdd.c:110`, `:939`; no
  matching `free`). After the 99-frame start-up clear that is 110 MB resident, after the 264-frame reset seen in
  `firmware/extracted/round7f-feedback-20261007/logcat-live.txt` 294 MB, on top of the library's 75 MB.
- **Missed vblanks during a waveform.** The scan-out loop runs at normal priority (`a6l_eink.rc:33`,
  `task_profiles ProcessCapacityNormal`; no real-time scheduling in `a6l_epdd.c`). In the saved logs 9 of 403 updates
  report missed vblanks during the drive (1, 1, 2, 5, 7, 7, 18 and 49), all reported "ok"
  (`a6l_epdd.c:1031`). On a video-mode link a missed flip means the previous drive frame is scanned again, which is an
  extra pulse on every pixel that frame was driving (inferred from how the link works, not measured on the panel).
  THIS IS AN EXISTING DEVIATION FROM THE WAVEFORM'S DC BALANCE, small and rare, mostly from the unstable 7 October
  rounds. The stall guard (`a6l_epdd.c:869-881`) only catches three slow flips in a row.

---

## 2. Hard limits

| Limit | Value | Why no software gets past it |
|---|---|---|
| Time step | 11.76 ms (85 Hz) | The waveform tables are counted in 85 Hz frames (header byte 0x85). SCANNING FASTER SHORTENS EVERY PULSE AND IS OUTSIDE THE WAVEFORM; not proposed. |
| Black to white, fully driven | 21 frames = 247 ms at 24-27 degrees; 18 at 27-30; 16 at 30-33; 11 at 43-48; 30 at 18-21; 72 at 0-3 | Ink response at +/-15 V. This is the panel. |
| Black to white, A2 | 9 frames = 106 ms (table 10 frames = 118 ms) at 24 degrees and above | Under-driven by design: lower contrast, needs a cleaning update afterwards. |
| Any 16-grey transition | 38 frames = 447 ms at 24 degrees and above (library: 39 = 459 ms) | Table length; ceiling 2.18 changes per second per pixel. |
| 4-level transition (DU4) | 24 frames = 282 ms at 24 degrees and above | Table length. |
| Cold | 16-grey 46 frames at 21-24, 55 at 18-21, 66 at 15-18, 131 at 0-3 degrees | USING A WARMER RANGE'S TABLE ON A COLD PANEL UNDER-DRIVES IT (WRONG GREYS, GHOSTS) AND IS OUTSIDE THE WAVEFORM'S TEMPERATURE RANGE; not proposed. The file covers 0-48 degrees. |
| Grey levels | 16 (the 5-bit states only add the two REGAL helper states) | More apparent levels only by dithering. |
| Contrast | Set by the film, the rails and VCOM (-2.40 V from the panel's own flash). Measured black is as dark as stock (`firmware/extracted/eink-round2-20261006/README.md:36-115`) | RAISING THE RAILS OR SHIFTING VCOM FOR CONTRAST IS OUTSIDE THE WAVEFORM'S CONDITIONS; not proposed. |
| Link | 40.046 MHz x 24 bit = 961 Mbit/s over 2 lanes; it carries 1.11 MB per frame of which 259,200 bytes are pixel data | Not a bottleneck: the frame rate is fixed by the waveform, not by bandwidth. |
| Power chip | Rails on in 55-72 ms; 20 ms rails-to-VCOM wait | Only paid on the first update of a burst if the rails are held. |
| CPU cost of the software controller | Library: 2.6-9 ms per frame measured (100-350 ms per 39 frames), up to 13.5 ms under load (525 ms per 39) and 12.2 ms at 0 degrees (1,814 ms per 149) | Below the 11.76 ms budget in normal use, above it in the worst cases: any streaming design needs an underrun rule. |
| Memory | Library 75 MB static; frame store 1.11 MB per frame, never freed | See 1.7. |

A useful way to read the table: **the ink needs about a quarter of a second to go from black to white at room
temperature, and a tenth of a second to get most of the way.** Everything above that in today's 0.8-1.6 s is software.

---

## 3. Where the implementation is below the limits, ranked by gain against effort

| # | Item | Gain | Effort | Panel risk |
|---|---|---|---|---|
| 1 | Scan frames out while they are generated (stock-style ring); hold the rails for the whole burst | Chained start-to-start 0.84 s to about 0.50-0.55 s; cold "sent to shown" 0.86 s to about 0.68 s; frees 110-290 MB | Small (one file) | Low if underrun is handled as described in 5.1 |
| 2 | Stop copying the front screen from scan-out memory: rear-sized compositor output, or NEON as an interim step | 0.3-0.5 s per update down to about 0.02-0.04 s (**GUESS** until measured); interim NEON about 0.1 s | Medium to large | None |
| 3 | Own per-pixel engine on the decoded tables: each pixel starts when it changes; DU for black/white pixels, 16-grey for the rest, cleaning by region | Black/white changes visible about 0.2-0.26 s after detection instead of 0.46 s plus queueing; concurrent regions; no whole-panel flash for cleaning | Large | Medium: it replaces the vendor sequencer; see 5.3 |
| 4 | Blue-noise threshold mask instead of 8x8 Bayer | Mid-greys lose the visible cross-hatch; same speed, same position stability | Small (`a6l_epdd.c:162-183`) | None |
| 5 | Sharpen and snap text before quantising | Thin strokes darker after the 1.5x/1.625x reduction; fewer dotted edges | Small (`eink_logic.c:354-396` output) | None |
| 6 | Render at 720x1440 for the e-ink instead of resampling 1080x2340 | Pixel-exact text: the largest possible sharpness gain | Medium; goes with item 2 | None |
| 7 | Ghost cleaning by accumulated damage instead of "every 10 updates" | Fewer needless flashes, cleaning where ghosts are | Small now (count changed pixels); regional only with item 3 | None |
| 8 | Real-time priority for the scan-out loop; treat any missed vblank in a waveform as a fault | Removes the extra-pulse cases in 1.7 | Small | Reduces risk |
| 9 | Library fast modes with a quality pass (exists: "auto", "fast", "fastest") | Little: mode changes cost 39-79 frames inside the library | None | None |

Notes on the points the task asked about:

- **Scheduling per region or per pixel; starting new updates for idle pixels.** Not possible with the library: it takes
  one picture and returns one frame sequence. This is item 3. It is what gives the smooth devices their feel.
- **Fast binary or 4-level modes for motion, quality pass afterwards.** The tables exist (DU, DU4, A2). Through the
  library they are whole-picture and carry transition penalties; with item 3 DU can be chosen per pixel with no penalty,
  because a DU pixel ends fully black or white, which is a valid 16-grey state. A2 leaves pixels under-driven, so
  anything touched by A2 needs a GC16 pass before 16-grey updates resume (the library's 79 frames do exactly that).
- **Dithering choice and where it runs.** Ordered dithering in the daemon is the right family: it keeps unchanged areas
  bit-identical, so REGAL drives only what changed. Error diffusion turned a 540-pixel change into 121,212 changed
  pixels (`firmware/extracted/eink-stock-analysis-20261006/README.md:231`) and must stay off for partial updates. A
  64x64 blue-noise mask is a drop-in replacement for the Bayer table. Temporal dithering is wrong for this technology:
  every flip costs a full waveform and wears the DC balance budget for no visible gain.
- **Frame differencing.** Already done for the decision (tiles + pixel damage) and, inside the library, for the drive.
  What is missing is acting on it: sending only damage, and not waiting for the previous update (item 3).
- **Ghost-clearing policy.** Today: forced clean after 10 updates when idle 1.5 s (`eink_logic.c:40-50`). Better:
  accumulate changed-pixel counts per tile and clean when a threshold is reached, on the next pause; with item 3 clean
  only those tiles.
- **Contrast and sharpening before quantising.** The tone curve exists (24, 232, 150). There is no sharpening step.
  Black level is not a software problem (2).
- **Copies, NEON, GPU.** Per update today: scan-out copy (uncached memory, about 60 MB/s), scalar compose, scalar
  resize, table dither, and three 1.11 MB copies per drive frame (library to ring, ring to store at `a6l_epdd.c:940`,
  store to DRM buffer at `:1011`). The per-frame copies are about 130 MB per update (**GUESS**: 30-40 ms in total);
  item 1 removes one of them. NEON helps compose and resize, not the uncached read.
- **Unused modes in the stock file.** DU4 only (1.4).

---

## 4. What the newer smooth devices do

| Device or project | What is public | Hardware or algorithm |
|---|---|---|
| Onyx Boox "BSR" | Onyx describes it as hardware plus software with four modes (HD, Balanced, Fast, Ultrafast) trading detail and ghosting for speed; reviewers and AnandTech describe a separate hardware module ("GPU") on the board. Internals are not published; a forum guess mentions a buffer memory and an FPGA. Battery life drops toward LCD-tablet levels in the fast modes. | Both. The extra chip does at high rate what is described for Modos below; the modes themselves are the usual fast-table-then-clean trade. The internals could not be determined. |
| reMarkable 2 | No hardware controller: the panel hangs on the SoC's LCD controller and a closed userspace "SWTCON" computes the drive frames, as on this phone. An open reimplementation exists; it lists per-mode phase counts for the 10.3 inch panel (DU 25, GC16 46 at about 24 degrees) and about 12 ms per phase, with a NEON encoder. | Algorithm, on the same kind of hardware as the A6L. The pen latency people praise comes from per-pixel scheduling and a fast binary table. |
| PineNote (Rockchip EBC) | Open DRM driver; the kernel extracts the tables from the vendor WBF file; grey conversion and dithering in software or by the SoC's 2D unit. Community driver branches add refresh-mode switches. Per-pixel phase tracking in those branches is from general knowledge, not fetched in this review. | Hardware does the scan-out; the scheduling is software. |
| Modos Glider / Caster | Open FPGA controller. Every pixel is its own update region with its own counter (16 bits of state per pixel); a pixel that changes again before it has finished is redirected ("early cancellation"); automatic per-pixel switch between a fast binary mode while the picture changes and grey once it is still; Bayer, blue-noise and error-diffusion dithering in hardware; processing delay under 20 microseconds; panels scanned at 60-85 Hz. Its documentation notes that GL16, GLR16 and GLD16 tables are identical in such files, as found here. | Algorithm, placed in an FPGA to make the timing exact. The panel is ordinary. |
| Newer E Ink film (Carta 1200, 1300) | E Ink claims about 20 % faster response and 15 % more contrast for Carta 1200 over Carta 1000; the 1300 figures are disputed and hands-on tests found little difference. | Hardware, but a modest step. Which generation the ED058TC7 is could not be determined. |

Sources: [Onyx BSR page](https://shop.boox.com/blogs/news/boox-super-refresh-bsr-technology),
[AnandTech on the Tab Ultra](https://www.anandtech.com/show/17627),
[eWritable on fast refresh](https://ewritable.net/guides/fast-refresh-technology/),
[yobert/swtcon](https://github.com/yobert/swtcon),
[remarkable2-framebuffer](https://github.com/ddvk/remarkable2-framebuffer),
[Rockchip EBC patch series](https://lists.infradead.org/pipermail/linux-rockchip/2022-May/032027.html),
[PineNote development notes](https://pine64.org/documentation/PineNote/Development/),
[Modos Glider](https://github.com/Modos-Labs/Glider), [Modos Caster](https://github.com/Modos-Labs/Caster),
[Good e-Reader on Carta 1200](https://goodereader.com/blog/?p=241191),
[The eBook Reader on Carta 1300](https://blog.the-ebook-reader.com/2024/05/03/e-ink-carta-1300-is-not-a-worthwhile-upgrade/).
Earlier research already in the repository: `docs/eink-investigation-20261002.md:801-815`, `:1031-1065`.

What carries over to this phone:

- Per-pixel scheduling, per-pixel choice of table, regional cleaning, blue-noise dithering: **yes**, all software; the
  phone has the same architecture as the reMarkable 2 and a faster processor.
- Early cancellation (redirecting a pixel mid-waveform): technically possible, but IT LEAVES THE VENDOR TABLES AND
  BREAKS THEIR DC BALANCE UNLESS THE ENGINE KEEPS ITS OWN PER-PIXEL CHARGE ACCOUNT. Not proposed here.
- A dedicated controller chip, faster film: no.

---

## 5. The top three proposals

### 5.1 Streamed scan-out and a rail hold that lasts the burst

**What and where** (`device/hisense/a6l/eink/src/a6l_epdd.c`):

- `generate()` (`:936-942`) and `gen_main()` (`:943-949`): turn the generator into a producer that fills a small ring
  (the library already writes into `ring[n % RING]`, `RING` = 5, `:85-93`) and blocks while it is full, instead of
  copying every frame into `frames[]`.
- `drive_job()` (`:980-1033`): replace "wait until all frames exist" (`:1004-1008`) and the copy loop (`:1011`) with a
  consumer that starts once a head start is available and flips frames as they arrive.
- Head start rule: from the measured generation time per frame of this update, start when the remaining frames are
  predicted to be finished before the scan-out reaches them (at 9 ms per frame: at once; at 13.5 ms per frame: after 5
  of 39 frames).
- Underrun rule: IF THE RING IS EVER EMPTY AT A VBLANK, FLIP THE IDLE (NO-DRIVE) FRAME, NEVER LEAVE THE LAST DRIVE
  FRAME ON SCAN-OUT. A REPEATED DRIVE FRAME IS AN EXTRA PULSE OUTSIDE THE WAVEFORM. AN INSERTED IDLE FRAME KEEPS THE
  PULSE COUNT AND THE DC BALANCE BUT IS STILL A PAUSE THE WAVEFORM DOES NOT CONTAIN; count it, log it, and treat more
  than a few per update as a fault (panel state unknown, recovery clean), as the stall guard does today.
- Rail hold: replace the fixed (tail - 1) / 85 window (`:1015-1020`, released in `serve()`, `:1348-1366`) by a hold
  that the mirror extends while a capture is in flight (a one-word hint sent from `queue_policy_frame`,
  `a6l_eink_mirror.c:802-813`, or simply 1 s). Stock held about 3 s. The rails then sit over idle frames, which drive
  nothing.
- Give the scan-out thread real-time priority and report any missed vblank inside a waveform as a failed update
  (`:1031`).

**Expected result**

- Chained update: 331 ms of waiting disappears; 837 ms becomes about 12 + 40 + 460 = **0.50-0.55 s**, the stock figure.
  That is 1.8-2.0 updates per second against 1.2 today.
- First update of a burst: generation no longer delays the rails; median 860 ms becomes about 28 + 61 + 118 + 460 + 12
  = **0.68 s**.
- With the longer hold, most updates of a burst are chained instead of 10-65 % of them.
- Memory: the frame store (110-294 MB) goes away.
- At 21-24 degrees add 94 ms to each figure (47 frames).

**Risk to the panel.** The frames and their order are unchanged, so DC balance and drive are unchanged, provided the
underrun rule holds. Rails held longer over idle frames is stock behaviour; the extra energy was not measured.

**How to test safely.** (1) Host test: the daemon already has a host-test flip hook (`A6L_EPDD_HOSTTEST`,
`a6l_epdd.c:634-637`); slow the generator artificially and assert that the flipped sequence is exactly the generated
sequence with only idle frames inserted and none repeated. (2) Dry run on the phone's library: the existing `--dry`
output (`write_a6lepd`, `:912-921`) must be bit-identical before and after. (3) On the spare phone: 200 back-to-back
updates at room temperature, underruns and missed vblanks must be zero, grey-ramp photo before and after.

### 5.2 A capture path that does not read scan-out memory

**What and where**

- Step A, small: NEON for luma/compose (`eink_logic.c:199-227`) and for the area resize (`:354-396`). **GUESS**:
  compose 69 ms to about 10 ms, resize 47 ms to about 10 ms. The uncached copy (157-283 ms) stays.
- Step B, the real fix: let the compositor produce a rear-sized, fence-completed buffer and read that. The repository
  already holds a checked plan for it (`firmware/extracted/eink-fenced-capture-20261003/feasibility.md`: system-side
  capture at 720/1080 x 1440/2340 scale, hardware buffer handed to the native side over a socket). For continuous use a
  persistent 720x1440 mirror target that delivers a buffer whenever the screen changes is better than one request per
  poll, because it also replaces the 100 ms polling with an event. This replaces `capture_drm()`
  (`a6l_eink_mirror.c:519-604`) and `resample()` (`:645-668`); the luma step stays, on 1.04 million pixels instead of
  2.5 million.
- Step C, clarity: in e-ink mode let Android lay the interface out at 720x1440 so that the buffer needs no resampling.
  Today every stroke is reduced by 1.5 across and 1.625 down, which is where the grey, soft text comes from
  (`firmware/extracted/eink-round2-20261006/README.md:36-115`). **GUESS** on feasibility: it needs a trial, because
  the front LCD then shows a scaled picture while the e-ink side is in use.

**Expected result.** Capture plus resize from a median of about 490 ms (3 planes) or 270 ms (1 plane) to about
20-40 ms (**GUESS**: one GPU composition, a 4 MB cached read, NEON luma; the feasibility note itself says this must be
measured). With 5.1, a page turn would appear about 0.55-0.75 s after the touch instead of 0.9-1.6 s. Compositor
scaling may be softer than today's area filter; compare thin fonts before switching, or go straight to step C.

**Risk to the panel.** None; nothing in the drive path changes.

**How to test safely.** One-shot captures compared pixel by pixel with today's path on fixed screens (thin fonts,
one-pixel rules, grey ramps, both orientations), with timestamps for request, fence, read and conversion, before any
switch-over; keep the existing path selectable.

### 5.3 An own per-pixel engine on the vendor tables

This is the step that corresponds to what the smooth devices do. It is the largest gain and the largest piece of work.

**What and where**

- New `device/hisense/a6l/eink/src/a6l_wbf.c`: parser for the waveform file at NOR offset 0x886 (1.4), with header and
  length checks, giving for each mode, temperature range and (from, to) pair the 2-bit code per frame.
- New `device/hisense/a6l/eink/src/a6l_pixel_engine.c`: per pixel the current state, the pending target, the table row
  and the frame index. Every vblank: emit each active pixel's next code, pack 720x1440 two-bit values into the data
  bytes of a drive frame whose control bytes come from the idle pattern (the daemon already derives it,
  `a6l_epdd.c:1073`), admit new targets for pixels that are idle. A pixel that is still driving keeps its waveform to
  the end and takes the newest target afterwards (no cancellation).
- Table choice per pixel, from the vendor file only: DU when the pixel goes between black and white (same pulse as
  GL16, 1.4); DU4 between the four DU4 levels; GL16 otherwise; GC16 on a tile for cleaning. A2 only in an explicit
  "fastest" mode and always followed by GC16 on what it touched.
- `a6l_epdd.c`: the drive loop becomes a continuous scan while any pixel is active; the `frame` command becomes "set
  targets" (`exec_cmd`, `:1224-1306`). The library stays for INIT and clears and as the reference in tests. When the
  engine hands back, the library's memory of the picture is brought up to date by one generation without scan-out (the
  existing `lib_only` path, `:1072`).
- `eink_logic.c` (`:26-75`): policy becomes per-tile (which table, when to clean).
- `a6l_eink_mirror.c` (`:802-813`, `:828-832`): send damage as soon as it is seen instead of whole frames gated on the
  previous update.

**Expected result**

- A black/white change (text, cursor, most of the interface after the tone curve) is complete 22 frames (259 ms) after
  admission at 24-27 degrees, 17 frames (200 ms) at 30-33 degrees, instead of 39 frames (460 ms) after the previous
  update has finished. Waiting for the previous update (0-460 ms today) drops to at most one frame for idle pixels.
- Typing echo and small interface changes: about 0.25-0.35 s after the change with 5.2 in place, against 0.7-1.6 s
  today (**GUESS** for the total; the waveform part is from the tables).
- Scrolling and animation: changes from successive captures overlap on the panel instead of queueing. No pixel can
  change faster than its table allows (DU about 4 times per second, A2 about 8.5, 16-grey about 2.2), so this is
  smoother, not video.
- Cleaning by tile: no whole-panel flash in normal use.
- CPU while anything is driving: **GUESS** 2-4 ms per frame on one big core with NEON (the library needs 2.6-9 ms; the
  reMarkable 2 drives 2.6 million pixels this way on a much smaller processor). Memory about 8 MB instead of 75 MB plus
  the frame store.

**Risk to the panel**

- THIS REPLACES THE VENDOR'S SEQUENCER. A BUG IN THE FRAME INDEX OR THE STATE BOOK-KEEPING GIVES EXTRA OR MISSING
  PULSES, WHICH IS A DC IMBALANCE THAT THE VENDOR LIBRARY CANNOT PRODUCE. The proposal itself uses only complete vendor
  table rows at the measured temperature, so a correct implementation stays inside the waveform's DC balance and
  temperature range.
- The REGAL neighbour rule (when the library uses states 29 and 31) is not known; without it edge ghosts are handled by
  tile cleaning instead. Image quality may differ from the library's; it is not a safety issue.
- Different pixels being in different tables at the same moment is how hardware controllers with regional updates
  work; it is new for this panel's vendor software, so watch for bleeding between neighbours in the trials.
- A late frame is more dangerous than today because the scan never pauses: the underrun rule of 5.1 and real-time
  priority are prerequisites.
- Starting a transition from a state the panel is not really in (after a failed update) must lead to a full clean
  first, as the daemon does today with `panel_unknown` (`a6l_epdd.c:923-927`).

**How to test safely**

1. Offline, no panel: for whole-picture updates where all pixels start together, the engine's frames must equal the
   library's bit for bit (DU against library mode 1, GC16 against mode 2 with force, A2 against the A2 mode), in the
   existing emulator harness and with the `--dry` frame dumps, in several temperature ranges.
2. Offline audit: over long random sessions, add up +1/-1 per pixel per frame and check it against the sums of the
   table rows used; any pixel that deviates fails the build. Check that every row is played from frame 0 to its end.
3. Spare phone only, room temperature (24-30 degrees), one table at a time: DU text, then mixed DU and GL16, then tile
   cleaning; photographs of a grey ramp and a checkerboard before, after 1,000 updates and after a night at rest, to
   look for retained images (the visible sign of DC imbalance).
4. Keep the library path as the default until the audits pass, with a property to switch back.

### 5.4 Small clarity items that can ride along

- Blue-noise mask in `ordered16()` (`a6l_epdd.c:162-183`): a table swap; verify that unchanged areas still produce zero
  changed pixels.
- Unsharp mask and near-black/near-white snapping on the 720x1440 grey image before it is sent
  (`a6l_eink_mirror.c:645-668`); tune on photographs of small text.
- Damage-based cleaning threshold in `pol_decide()` (`eink_logic.c:40-50`).

---

## 6. What could not be determined

- How Boox BSR works inside (not published).
- Which film generation the ED058TC7 uses and its datasheet response time.
- The library's rule for the REGAL helper states, what it does with grey targets in DU mode, and the meaning of the
  undecoded bytes after the tables in the waveform file; the file checksum was not verified.
- The cadence of the current rel3/rel4 images: every mirror measurement in the repository is from 6-8 October.
- The real cost of the compositor capture, the CPU cost of an own engine, and the idle power of the rails during a
  longer hold: all estimates above are marked.
- Whether a missed vblank really rescans the drive frame on this bridge (inferred, 1.7), and how the panel behaves when
  the power chip's sensor is warmer than the glass.
