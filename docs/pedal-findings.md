# What the pedal actually does (phase 0)

Measured 2026-12-13 on a real ToneX One, OpenRig v1.4.96 (pedal firmware 1.3.60) running from
RAM, with a dual-amp preset playing (80% CPU) unless noted. "Missing samples" come from the
pedal's own output-underrun counter.

> **Correction, same day: the dropout results below are not proof of clean audio.** The user was
> playing during the tests and heard many glitches. The counter misses the likeliest kind: when
> the output buffer runs low "e.g. after a SysEx upload", the firmware inserts 1 ms of silence
> (`codec_write_48` in `codec.c`) without counting it, and `codec_read_48` skips input the same
> way. Some of what was heard came from the tests themselves (about 130 counter reads at ~12 ms
> of silence each, and constant part changes). How much loading adds is **unknown** until it is
> heard, or recorded from the pedal's analog output.
>
> **Later the same day: passed by ear.** The user played through `play.py` and reported everything
> smooth, no glitching, apart from the pitch glide sometimes. See the listening test below.

## Results

| Question | Result |
|---|---|
| Read a preset and its captures | 6 presets in 0.3 s, all checksums good |
| Write a preset to another slot and read it back | Bit-identical, including EQ bands, 4-tap, mics, split, beat divisions, short/long/dual IRs |
| Are the other slots and the playing sound touched? | No, byte-identical afterwards |
| Time to load a preset | ~75 ms with one amp capture, ~140 ms with two |
| Time to load a 6-part song | ~0.5 s, worst 0.58 s |
| Dropouts from loading | None counted over 540 preset loads, but the counter misses padded silence (see above) |
| Dropouts from part and song changes, also while loading non-stop | None counted (same caveat) |
| Dropouts from live type changes, effect on/off, sweeps, master EQ | None counted (same caveat) |
| Highest CPU seen | 87% (dual amp + delay + reverb + master EQ + glide) |

The counter only sees missing audio. A click from an abrupt change in sound needs ears, or a
recording: see "Still open".

## Listening test (the user, 2026-12-13)

Everything in `play.py` smooth, no glitches, except the Pitch Glide "sometimes a bit glitchy".

From the source, the glide is most likely the effect's own limit, not CPU: `pitch_voice_step` in
`fx.c` re-joins short pieces of the signal, two joins per 1024 samples of drift (about 94 a second
at +12 semitones), looking for one best match within 6 ms. Single notes match well, chords often
have no good match. CPU is not ruled out: each search is a short extra load. To tell them apart,
compare single notes with chords, and part 4 (about 46% CPU) with part 2 (about 80%).

## Rules for the controller firmware

1. **Pause ~10 ms before every capture commit (`0x12`).** Straight after the chunks, the commit
   can cost about 0.2 ms of counted audio. With a 5 ms pause: none in 480 captures. Uncounted
   1 ms gaps may remain, here and while sending chunks at full speed. Slower pacing is untested.
2. **Protect the old slot as well as the new one for 0.5 s after a part change.** The old one is
   still sounding. A `PING` reply can also be older than the last part change, so treat both the
   reported and the requested slot as playing.
3. **Never use `0x02` (audio counters) while someone plays.** It stalls the pedal for ~12 ms.
4. **Load in slices of a few ms** so a footswitch press never waits for an upload.
5. **Sync with `36 05 <token>` (token 100-127), not `PING`.** That is what OpenRig does.
6. **At most 6 of the 16 slots can have a second amp capture.** Two slots using the same one still
   count as two. Loading a 7th silently removes Amp 2 from another slot, so count before loading:
   current song first, then as many parts of the next song as fit.
   Cab 2 IRs and long IRs have the same rule with a limit of 4.
7. **Any save on the pedal writes all 16 slots to flash**, temporary ones included. Auto-save is
   paused only while we keep pinging. If the controller disconnects mid-gig and someone turns a
   knob with auto-save on, the temporary songs overwrite the stored presets. So: keep auto-save
   off, and keep an OpenRig backup.
8. An empty slot that has been written can't be made empty again without a flash command. A
   power-cycle does it.
9. Uploading a capture to amp 1 also renames the slot.
10. The per-slot "type memory" (`0x19`/`0x1A`: settings remembered for effect types a block had
    before) is not carried by the state commands. It only matters for live type changes (`0x18`),
    where a block may come back with settings from an earlier song. Send all four settings after
    a live type change, or write the memory too.

## Settings the pedal keeps twice (from the source)

`dsp_sync_legacy_knobs_to_fx` in `dsp.c`: Amp 1's Input and the first three settings of block 5 also exist
as "gain, bass, mid, treble" in the preset, and after every preset change those win over the block's own
values. So both must be written alike (`tone_knobs_out`). Until 3.1, changes to them made on the
touchscreen were heard, kept, and lost again when the part was loaded anew.

## Dual-amp presets switch differently (from the source, not yet timed)

`nam_plan.h`: the pedal has two amp engines. The gapless change (the new amp warms up while the old
sound plays on) needs a free engine, so it does not apply when the new preset plays two captures.

| Change to | What happens |
|---|---|
| A preset playing one capture, with an engine free | Old sound continues, then 8 ms out, 10 ms in |
| Two captures, the same pair as now, in the same amp blocks | No reload: 8 ms out, set-up, 10 ms in |
| Two captures, at least one different | 8 ms out, silent reload plus 8 ms hold, 10 ms in, with engines that are not warmed up. The source describes a muffled thump for this case |

So songs should use one amp pair for all their parts, varying effects, levels and amp on/off, and
change pairs between songs. An amp that is loaded but off costs no reload when it comes back on.

**In the starting library this happens on every change between Clean and the rest:** "LP Vox/Match"
(and the Test Trem sounds) plays two captures, all others play one other capture. Changes among Drive,
Lead and Ambient, or between Clean and the Trem sounds, keep their amps and are plain fades.

A second `0x27` while the pedal is still putting the last preset in place also takes the third row,
whatever the presets. The web page's play buttons did that until 3.0.2.

## Still open

- 2026-12-13, the user: slightly more pop on part changes with WiFi on than off. The controller sends
  the same messages either way. Suspect electrical noise from the radio, or a comparison of different
  sounds. To tell: the same two parts with the same capture, WiFi on and off.

- Length of the gap when changing to a different amp pair.

- Pitch Glide: effect limit or CPU (see the listening test).
- Master EQ: `64 64 64 42` raised no complaint by ear; not measured.
- Power-cycle test with the firmware installed (phase 0, step 7). In RAM mode nothing can reach
  flash, so the test means nothing yet.

## OpenRig v1.5.11 (pedal firmware 1.3.68), checked 2026-12-14

From the source (`reference/openrig-v1.5.11`, compared with v1.4.96), then on the pedal the same day
from RAM (Step 1): `probe.py roundtrip` passed (every copy identical, including the 1.3.68 records
and the controller's reset; loads ~90 ms with one capture, ~155 ms with two; CPU 85% with the
dual-amp preset playing, was ~80%), and the user found `play.py` clean. Then installed with Step 3.

**Unchanged:** every command the controller sends and its reply, except the two below; capture
and IR formats and their conversion (the web page still makes the same bytes); `fx_curves.h`,
`tempo.h`, `nam_plan.h`, `ptype.c`; amp and cab lists.

**Changed, and what the controller does about it (3.5):**

| Change | Effect on us | 3.5 |
|---|---|---|
| Stored-preset reply (`0x63`) is 55 bytes longer: Dynamic EQ (32), NAM calibration (9), extra EQ cuts (12), delay ducking, freeze motion, all before the 7 scalars | 3.4 refuses it: "isn't tested with this controller: songs are off" | Reads both layouts into the 1.3.60 layout the library keeps |
| Three new per-slot records (`0x57` Dynamic EQ, `0x59` NAM calibration, `0x5B` per-block EQ cuts). Our slot writes don't touch them, and only clearing a slot (`0x4D`, writes flash) resets them | A part would play with whatever the slot's previous preset had: up to +-24 dB of NAM level, cuts on our master EQ | After every slot write: neutral Dynamic EQ and NAM calibration, and clears each EQ cut `0x5C` reports. RAM only |
| `0x3F` takes two optional bytes (ducking, freeze motion) | None: with our 5 settings both go to their defaults on a slot that isn't playing | Unchanged |
| Meters (`0x42`) 56 -> 60 bytes (Dynamic EQ bands) | 3.4 drops every meter message | Takes both |
| Effect category 15, Dynamic EQ | 3.4: the web editor fails on it, the controller files it as the block's default type (tempo could write delay times into it) | Shown by name, not offered; its bands aren't kept |
| Delay Feedback/Mix range wider, new delays start at ~370 ms | Existing delays come out slightly stronger | Listen to delay-heavy parts |
| Each extra EQ block gets its own cuts instead of sharing the first EQ's | Our master EQ no longer picks up a part's EQ cuts | Better than before |
| `#58`: no pop leaving a preset with two NAMs in a Y-split | May fix the Clean (two amps) to one-amp pops | Listen |

Not kept yet (presets using them are copied without, and say so): Dynamic EQ bands, NAM Input
Cal and Output mode, cuts of a second EQ (kept since 3.17).

**3.7:** the library keeps delay ducking and freeze motion in bytes 266 and 267 (the 1.3.60 layout's
pedal-wide BPM, which the controller never used), marked by byte 207 = 2 (`orl_lib_layout`; a sound from
before gets 0 for both). `0x3F` is sent with both. Editing a sound changes these settings on the preset
playing without reloading it: `0x3B`, `0x3F` and `0x4B` with slot `0x7F` (35, 8 and 24 bytes) change
only the pedal's RAM (`dsp_set_eq_ext/-1`, `dsp_set_fx_tone/-1`, `dsp_set_mtap(-1)`), and are the only
`0x7F` forms `orl_allowed` lets through, at the live level.

**Vetting on the pedal** (plan, "Keeping up with OpenRig"): with 3.5 on the controller and the
pedal on the PC, OpenRig v1.5.11 Step 1 (RAM only), then `probe.py info`, `probe.py roundtrip`
and `play.py` (they handle both versions). If good, Step 3, then the controller.

## OpenRig v1.5.15 (pedal firmware 1.3.73), checked 2026-12-15

From the source only (`reference/openrig-v1.5.15`, compared with v1.5.11; four releases: 1.3.69 to
1.3.73). Not on the pedal yet.

**Unchanged:** ping (`0x41`), preset names (`0x2A`), the slot writes `0x35`, `0x3B`, `0x3C`, `0x4B`,
`0x4F`, captures and IRs (`0x13`/`0x15`/`0x11`/`0x12`/`0x16`, `0x55`/`0x56`), EQ cuts (`0x5C`/`0x5B`),
NAM calibration (`0x59`), auto-save (`0x22`), the barrier (`0x36`); capture and IR formats; amp and cab lists.

**Changed, and what it does to 3.8:**

| Change | Effect on 3.8 | To do |
|---|---|---|
| Version 1.3.73 | `orl_fw` says unknown: "isn't tested with this controller: songs are off" | Know 1.3.73 |
| Stored-preset reply (`0x63`) and the live dump (`0x73`, the reply to every `0x4F` tempo write): reverb extras (1 byte, 323), then `<n>` and n x (`<block>` + 32 bytes), each Dynamic EQ block's own bands, before the scalars. 338 + 33n bytes, up to 668 | 3.8 calls every preset an unknown layout. And a reply over 400 bytes (`ORL_MAX_FROM_PEDAL`) is dropped: a preset with two Dynamic EQ blocks can't be read, and with three playing, every slot write times out on its `0x73` | Read the new layout (scalars at 325 + 33n), flag Dynamic EQ as now; receive up to 700 bytes |
| `0x3F` takes a 9th byte: reverb extras (bits 0-1 the Shimmer Plate interval). Without it the slot keeps what it had; no slot write resets it (only `0x4D`, which writes flash) | A Shimmer Plate would play with the interval of the slot's previous preset | Send it on 1.3.71 or later; keep it in the library |
| Reverb type 7, **Shimmer Plate** (Decay, Damping, Mix, Shimmer; interval +1 oct / fifth / oct + fifth / -1 oct). Older firmware plays it as Hall | Not in the editor's list (`effects.js`, `fx_names.c` are from 1.5.11's catalogue) | Regenerate from 1.5.15's `sysex-catalog.json`; the interval in extras.js |
| Tempo division 6, **1/16** (1.3.69). Older firmware reads it as Free | Not offered; a preset using it shows an unknown division | Offer it on 1.3.69 or later |
| Dynamic EQ per block: `0x57`/`0x58` take an optional block. Without one (what we send): the setting for every block, and each block's own is dropped | None: our reset after a slot write (`0x57`, 33 bytes) still resets every block | Run the reset on 1.3.73 too (now `== ORL_FW_68`) |
| Meters (`0x42`) 60 -> 100 bytes (4 Dynamic EQ bands x 10 blocks) | 3.8 drops every meter message: the editor's meters stop | Take 100 |
| PARAMS 30 -> 31 values (44, **Pedal Lock**: knobs and ALT, or also the footswitch; persisted) | None (`orl_parse_params` takes any count) | Not from the controller: it writes flash. Set it in the OpenRig app if wanted |
| 1.3.72: a capture or IR loaded (not silently) into the preset playing marks it unsaved; a flash save keeps the saved copy of every unsaved preset | None: our uploads are silent and go to slots not playing; we never save | - |
| 1.3.70: USB-MIDI replies no longer wait 200 ms or get lost when a request comes in meanwhile | Replies come faster; requests we pipeline (`0x11` chunks) may now all be answered | Check timing on the pedal |
| New `0x2E`/`0x2F` (verified backup) | Not ours: `orl_allowed` refuses them | - |

The tools need the same: `tools/probe/codec.py` (for `probe.py roundtrip` on 1.3.73) and the simulator
(`tools/sim/sim.c`, a `fw73` mode next to `fw68`).

**3.9** (tested on the PC: unit tests, the page in a browser, the simulator on 1.3.60, 1.3.68 and 1.3.73):
knows 1.3.73 and reads its stored-preset reply (scalars at 325 + 33n; the Dynamic EQ list is skipped and,
as before, a preset with a Dynamic EQ block is copied without its bands). Receives up to 700 bytes.
Meters take 56, 60 or 100 bytes. The library keeps the reverb extras in byte 197 (the pedal's "Cab 1 IR
is long", which the library knows from the IR), marked by byte 207 = 3 (`orl_lib_layout`: a sound from
3.7 or 3.8, mark 2, gets 0, +1 octave). `0x3F` always has 9 bytes, on the playing preset too: 1.3.60 and
1.3.68 read the first 6 and 8 and ignore the rest (checked in their source). The reset after a slot
write runs on 1.3.68 and 1.3.73. Shimmer Plate and 1/16 are in the editor's lists; the page warns
when the pedal is older than 1.3.71 (`/api/now` has the pedal's version). 1/16 plays on any firmware: the
controller works delay times out itself and sends them as Free.

**Vetting 1.3.73 on the pedal:** with 3.9 on the controller and the pedal on the PC, OpenRig v1.5.15
Step 1 (RAM only), then `probe.py info`, `probe.py roundtrip` (it now also writes a Shimmer Plate interval
and two Dynamic EQ blocks with bands of their own, and checks the controller's way of writing a slot) and
`play.py`. If good, Step 3, then play songs through the controller.

## OpenRig v1.5.16 (1.3.75) and v1.5.20-rc.1 (1.3.81), checked 2026-12-18

From the source only (compared with v1.5.15) and with 3.15.1's own parsing code on the PC. Not on the
pedal yet. **3.15.1 and older don't work with either**: not just the release candidate, also v1.5.16.

**Unchanged:** preset names (`0x2A`), the slot writes `0x35`, `0x3C`, `0x3F`, `0x4B`, `0x4F`, captures and
IRs, EQ cuts (`0x5B`/`0x5C`), NAM calibration, meters (100 bytes), restart into the loader, USB ids, the
command and effect lists (`sysex-catalog.json`).

| Change | Effect on 3.15.1 | 3.16 |
|---|---|---|
| Ping (`0x41`) 24 -> 43 bytes (1.3.75: board and chip number), 44 (1.3.81: the processor's temperature in °C, byte 42, 127 = can't tell; shown on the web page since 3.18). Bytes 5 to 22 as before | Takes 24 only: never connects | Takes 24 or more |
| Versions 1.3.75, 1.3.81 | Unknown: songs are off | Knows both; 1.3.74 and 1.3.76 to 1.3.80 stay unknown |
| 1.3.77: each graphic or parametric EQ block has bands of its own. In `0x63` and `0x73`: `<n>` and n x (`<block>` + 32 bytes), after the Dynamic EQ list and before the scalars. 339 + 33 x (Dynamic + band EQ blocks) bytes, up to 669 | Every preset an unknown layout | Reads it. 3.16 kept only the first band EQ's in the chain; 3.17 keeps them all (below) |
| `0x3B` takes a 36th byte, a block: the bands of that EQ alone (cuts only with block 5). Without it: every block's, and each block's own is dropped | None | Used for the master EQ |
| Meters also come while the tuner is on (silent) | None | - |
| Delay and reverb tails ring on into a part without that effect (Trails) | Heard, not seen by the controller | - |

**3.16, master EQ:** on 1.3.77 and later it also plays in parts whose sound has its own band EQ. The sound's
bands stay the preset's (`0x3B` without a block) and the master EQ's go to its block (`0x3B` with it), in
the slot and live. Live, only the blocks whose bands change get a message: one without a block would put
the sound's bands on the master EQ for a moment.

**3.17, every EQ keeps its own bands and cuts** (an EQ for each amp and one after the mixer, for example):
`orl_state_t` grew from 275 to 695 bytes: 35 for each of the blocks 0 to 11, from byte 275. 32 are the
block's own bands (byte 31 has 0x40; without it the block plays the sound's, byte 151 on), 3 its own low cut,
high cut and slopes (0x40 = has some). Block 5's cuts stay where they were. `orl_eq_tidy` gives a sound one form: the
sound's bands are those of the first band EQ in the chain, own ones are kept only where they differ. Sound
files with nothing in the new part are written as before (RLT1), so earlier controllers can read them; others are
RLT2, which they can't. The master EQ's bands and cuts go into its block's part of a resolved state.

What the pedal can play of it:

| Pedal firmware | Bands | Cuts |
|---|---|---|
| 1.3.60 | One set for all band EQs: those of the first one in the chain that is on | One set for all EQs |
| 1.3.68, 1.3.73, 1.3.75 | The same | Each EQ's own: block 5 and three others |
| 1.3.81 | Each EQ's own | The same |

The library keeps all of it whatever the pedal runs, and the sound editor says when the pedal can't play it.
The master EQ takes one of the three when it has cuts; if a sound's EQs use all three, it steps aside there.
OpenRig 1.5.20's files (`eq_ext.blocks`, `eq_cut_ext`) are imported with every EQ's bands and cuts. Sounds copied
from the pedal before 3.17 have lost a second EQ's own cuts and bands: copy them again.

**Vetting on the pedal:** 3.17 on the controller, the pedal on the PC, OpenRig v1.5.20-rc.1 Step 1 (RAM only),
then `probe.py info`, `probe.py roundtrip` (it now also writes two band EQs with bands of their own) and
`play.py`. Then songs through the controller, one with several band EQs of its own and the master EQ on. If good,
Step 3.

## OpenRig v1.5.20 (1.3.83) and v1.6.0-rc.2 (1.4.1), checked 2026-12-19

From the source only, and with the controller's code on the PC against a simulated 1.4.1. Not on the pedal yet.
**3.19 and older don't work with either**: songs are off, and with 1.4.1 playing preset 17 or higher it never connects.

1.3.83 speaks the same protocol as 1.3.81. 1.4.1:

| Change | 3.20 |
|---|---|
| 150 presets instead of 16. Ping (`0x41`) is 45 bytes: byte 8 is the low 7 bits of the preset playing, byte 43 the high ones | Reads both. Uses presets 1 to 16 only, as before; one above 16 may be playing when it connects |
| New effects: Pattern Slicer (category 7), and category 15 beside the Dynamic EQ: Galactic, kCyberCity, Lo-Fi Delay, Lo-Fi Reverb, Resonator, FB Looper. At most two of each of those six in a preset | In the sound editor with their own names, limits and tempo. On an older pedal such a block is left out of what plays; the library keeps it |
| New settings per preset: Fine Mix, Unity level, the looper's place, an output level for each block, four further settings for each block | Kept in the library (below), edited live. The looper's place is kept and sent, without a control for it |
| `0x6B`, answered by `0x53`: sub 1 flags, 2 output levels, 3 a block's further settings, 4 looper, 7 read all of a preset's (81 bytes). `0x7F` = the preset playing | Used. Subs 5 and 6 (the pedal's own footswitch) write flash at once: refused by `orl_allowed` |
| The slot write (`0x35` ...) doesn't reset those settings | Reads them with sub 7 after each slot write and sends what differs |
| Presets live in a new flash area. Old ones are read from the old area at start and written to the new one at the first save; the old area is never erased. Started in RAM, the firmware writes no flash | - |

**3.20, the library:** `orl_state_t` grew from 695 to 767 bytes: flags at 695, the looper's place at 696, output levels
from 697 (64, the default, is kept as 0), further settings from 711 (14 x 4, 0 = default). Sounds that use it are RLT3
files, which a controller older than 3.20 can't read; others are written as RLT1 or RLT2 as before.

**3.49, Dynamic EQ:** the bands are kept and sent, for each block. `orl_state_t` grew from 767 to 1151 bytes: 12 x 32 from
767, as `0x57` takes them, all zeros = the pedal's usual ones. Sounds with bands of their own are RLT4 files, which a
controller older than 3.49 can't read; others are written in the older forms as before. Live, `0x57 7F <32> <block>` changes
RAM only and has no reply worth waiting for; to a slot it is followed by `0x4C`. Before 1.3.73 the message has no block and
sets all of them, so the first one that is on decides. What each band does comes in the meters' last 40 bytes (4 x 10 blocks).

**Found in the source, not heard:** `dsp_set_mtap` (`dsp.c`) keeps only `MTAP_FLAG_FREE` of the flags it gets, so the louder
4-tap (`MTAP_FLAG_LOUD`) can't be switched on over SysEx. The OpenRig app already scales the tap levels for it, so a 4-tap
delay edited in the app on 1.4.1 comes out about 10 dB quieter. The controller never sends that flag, and files made for
the louder scale are converted when they are added.

**Vetting on the pedal:** 3.20 on the controller first. Then 1.4.1 in RAM from More > Pedal test firmware
(`tools/pedal_bundle.py`). A permanent install only after that.

## OpenRig v1.6.2 (1.4.16) and v1.6.3-rc.1 (1.4.17), checked 2026-12-24

From the source (rc.17 44a9f67 to v1.6.2 5c9f202 and v1.6.3-rc.1 7f8e147). Not on the pedal yet. Nothing the controller
sends or reads changed, so 3.33 takes both as it takes 1.4.5. 1.4.15 was never published: songs stay off with it.

- **Part changes (#157):** upstream wrote its own fix; PR #164 is not in it. Two presets with the same capture
  (recognised by its weights, so our copies in different slots count) keep the amp playing and change only what differs.
  With different captures the new one warms up first, then they cross over in 10 ms. With Trails off (our Cut tails) and a
  delay or reverb in either sound, it is still a fade with a dip of about 10 ms. The ToneX One keeps 12-sample blocks and
  the 36-frame cushion of 1.4.14. The maintainer reports no gaps with our three presets on their own pedal.
- **Drop Tune:** our rewrite (#169) is in. The Harmonizer's second voice (#168) is not: 1.4.16 plays voice 1 alone.
- **Knobs glide** to a new value in about 20 ms, also for values sent over SysEx, so the controller can sweep one from an
  expression pedal without zipper noise. Delay Time crosses over instead.
- **The pedal's own MIDI map** can move an effect's other sliders (action 28), and one controller several of them. The map
  is changed with `0x36`, which `orl_allowed` refuses; the controller can send the values itself.
- `0x6B` sub 9, the footswitch options, is written to flash when set: refused by `orl_allowed`.
- New delay, Twin Echo: model byte 11 (a number of the Gate). Older firmware plays it as a Gate. In the editor from 3.36 on, see below.
- 1.4.17 changes only the Input Pad, which the controller doesn't use.

## Twin Echo, and our test build that has it, 2026-12-25

Two echoes in a row, the second repeating the first (OpenRig 1.6.2, pedal 1.4.16). Its type byte is 11 in every effect block:
category 1 (Gate), type 3, which no Gate uses. `orl_category` and `orl_sub` (C), `catOf` and `subOf` (page) turn it into
Delay type 8; nothing else should take the byte apart. Its settings besides the knobs are `fx_ext_p` 1 to 3: Mod Rate
(0 = unset, plays as 45, 0.5 Hz), Saturation (0 = unset, 39, 30%), Spacing (0 to 3: 3/4, 2/3, 1/2, 0.618). The first,
`fx_ext_p[0]`, is any delay's own Kill Dry; the controller has one Kill Dry per sound and keeps it at 0.

A pedal without it gets the Modulated Delay instead, with the same time, feedback and mix (`tone_twin_fit`). The library
keeps the Twin Echo.

Our branch `pedal-sweep4` (local; 1.4.14 with the second harmony voice, our Drop Tune, the pedal glides) has it too.
It reports 1.4.14 like the official one, so it says so in the answer to HELLO: feature bit 13 (`m[15] & 0x40`), which
counts only together with 1.4.14 (`orl_has_twin`). OpenRig gives those bits out from the low end; 7 was the last.
`fx_twin.c` is OpenRig's, unchanged, but 1.4.14's delay code around it is older: a change between the Twin Echo and
another type clears the line (up to 25 ms), and a tail that never dies ends after 10 s without 1.4.16's fade. The looper's
longest loop is 3 s shorter. OCRAM is exactly full. Not on the pedal yet: neither its sound nor its CPU cost is known there.

## The Harmonizer's second voice (our test build), 2026-12-22

Two Harmonizer blocks in a row don't make a three-part harmony: the second one shifts the first one's output too. Our
branch `harmony-voice2-pr164` (local, on OpenRig's PR #164 at 3c8cbc1) gives the Harmonizer a second voice from the same
tracked note. It is kept in the block's further settings (`fx_ext_p`, 0 = off as before): interval 1 to 8
(-6th ... +6th), balance (0 or 64 = both full), spread. Official firmware ignores them and plays voice 1. The controller
has them from 3.31 on. The test build reports 1.4.14, so the controller can't tell it from the official one.

On the PC: in A major a 3rd up and a 4th down give exactly those two notes. With the second voice off the output is bit for
bit the old one (compared on v1.6.0 and 1.4.12, before the move to #164). On the rig, with controller 3.31, the harmony works well. Its CPU cost isn't measured.

## OpenRig v1.6.0-rc.14 (1.4.11), rc.15 (1.4.12) and rc.17 (1.4.14), checked 2026-12-22

From the source (rc.12 to rc.17 44a9f67; rc.13 and rc.16 were never in git). Nothing the controller sends or reads
changed, so 3.30 takes all three as it takes 1.4.5.

- rc.14 and rc.15: a faster NAM engine (upstream says 6 to 9% less CPU on the ToneX One), still 48-sample blocks.
- rc.17: the ToneX One goes to 12-sample blocks at 192 kHz (`DSP_BLOCK_SIZE=12`, `CODEC_OSR=4`). The audio cushion is
  36 frames (0.75 ms) instead of 144 (3 ms), and the switch work runs in much smaller slices, only while enough audio is
  buffered. Upstream measured it on the full-size pedal only. A 48-sample build of rc.17 fails its own check
  (DTCM stack headroom 8540 B < 12288 B), so it can't simply be built the old way.

On the rig, CPU as the pedal shows it:

| Sound | 1.4.12 | 1.4.14 |
|---|---|---|
| Two amps, slapback, room | 78% | 88% |
| Harmonizer, tape delay, Cloud | 56% | 64 to 79%, jumping |
| Tremolo | 79% | 87% |

1.4.12 plays and switches cleanly, about 10 points below what 1.4.9 showed on the same sounds (86 to 90%). 1.4.14
stutters and drops out, and part changes leave silent gaps. Reported upstream.

## OpenRig v1.6.0-rc.10 (1.4.7), rc.11 (1.4.8) and rc.12 (1.4.9), checked 2026-12-20

From the source (rc.8 d23c05a to rc.12 a9643e5). 3.26 says "songs are off" on all three; 3.27 takes them as it takes 1.4.5.

| Change | 3.27 |
|---|---|
| 1.4.7: the beat clock from #141, safe at any audio block size, the same `0x4F 04` and feature bit 7 | Beat 1 works as with the fork's builds |
| 1.4.7: Knob Pickup (45) and Input Pad (46), both off by default. The answer to `0x77` has 33 values instead of 31 | Not used; the parser goes by the count it gets |
| 1.4.8: a delay's further setting 0 is its own Kill Dry (0 = the preset's, 1 = off, 2 = on). A Spring reverb's further setting 1 is its Drip (0 = 75% as before) | Kept when copying, as all four further settings are. Delays never used setting 0 before, so what we have is 0 = as before. Not in the sound editor yet |
| 1.4.8: a new Spring reverb, heard without changing anything | Listen to sounds with one |
| 1.4.8: changing a block's type with `0x37` clears its further settings when the kind of effect changes | We don't send `0x37` or `0x18` |
| 1.4.9: the fix for #143 (the 3 ms ring on the ToneX One again, and the preset switch work without the 4-block wait) | The same as our AB test build, which fixed the stutter on the rig |

## OpenRig v1.6.0-rc.4 (1.4.2), rc.6 (1.4.4) and rc.8 (1.4.5), checked 2026-12-20

From the source, and with the controller's code on the PC against a simulated 1.4.5. Not on the pedal yet. 3.25 and older
say "songs are off" on all three.

| Change | 3.26 |
|---|---|
| 1.4.2: the louder 4-tap scale (`MTAP_FLAG_LOUD`, levels up to 2 instead of 0.6) really switches on | Kept from files and presets, shown and edited in its own dB. For an older pedal the levels go back to the old scale, as far as it goes (`tone_taps_fit`). New taps still use the old scale |
| 1.4.4: Level Trigger per preset. The meters (`0x42`) get one byte more (101), the answer to `0x6B 07` 11 more (92), and `0x6B 08` reads or sets it | Not kept, and switched off in the slots we write, because the slot write doesn't reset it. Copying a preset that uses it says "partly copied" |
| 1.4.4: new further settings, 0 = as before: Expander Max reduction, Modulation of the Spring, the plates and Cloud, Acoustic Sim Pick attack, Voltage Sag Volume collapse | In the sound editor and the library |
| 1.4.4, heard without changing anything: a reverb's Mix above half now also turns the dry sound down (fully wet at 127; up to half is as before). The gate's threshold reaches lower in its bottom quarter (the rest is the same), the Expander's ratio, knee and release go further, the Voltage Sag also drops the volume, Spring and Lo-Fi Reverb ring longer | Nothing to do here. Listen to sounds with those |

`firmware/updates/pedal-1.4.5-beat-clock.orb` is rc.8 plus the beat clock (fork branch `beat-clock-rc8`). The full-size pedal
has 0.5 ms audio blocks since 1.4.2: the first version of the beat clock would have run at twice the tempo there.

## Expression pedals: what steps and what glides, 2026-12-25

Up to 1.4.14 the CryBaby Wah's position, the amps' Output and the mixer's levels jump to each new value: moved by a
foot (steps of 1/127), they click. 1.4.16 glides all three (issue #170, from the source). Our branch `pedal-sweep`
(on 1.4.14, not published) does the same: 8 ms for the wah, twice 8 ms for the volumes. With one stage of 8 ms a volume
still ticked a little near silence, by calculation up to 46 dB under the note, now 56 or more.

Heard on the rig with that branch and 3.35: the wah and all three volume curves feel right, no clicks on a sound
at 93% CPU. That percentage is the effects' own time only: the audio conversion and the messages come on top, which
is why the controller sends a volume every 20 ms at most.

3.56 lets a pedal move any slider. From the source of 1.4.20, not heard yet: every effect's four knobs, the amps' knobs, the output
levels, the wet cuts and the further settings glide over about 10 ms. An EQ's bands and its low and high cut don't: each message works
the filters out anew, so a fast sweep of a frequency may be heard as fine steps. The controller sends two messages for each reading of the
pedals (10 ms) at most, taking turns, so eight controls on one pedal get about 25 steps a second each.

## The tuner as standby (from the source of 1.4.14, not measured), 2026-12-24

With the tuner on and muted, `dsp.c` returns before the looper, the amps and the effects; its comment says about 5% CPU.
3.34 turns the screen's backlight off after 5 minutes without a string. The main LED's slow pulse while the tuner is on
is drawn by the pedal (`draw_normal_leds` in `pedal_ui.c`). The LEDs can be dimmed (64 steps), but no message sets
them, so changing that takes a change in the pedal's firmware.

## Tempo on tremolos, and the beat clock, 2026-12-19

The user's recording of the Optical Tremolo, 1/8 at 113 BPM, 36 s: 113.635 BPM, steady within about 3 ms. Not drift:
Rate has 128 steps and the nearest one, 44, is 3.7878 Hz = 113.634 BPM. Steps are 2.5 BPM apart for eighths, so any
tempo can be up to 1.2 BPM off. The pedal's own tempo sync picks the same step. Delays are rounded too, but start
again with every note, so nothing adds up.

Fixed in the fork (branch `beat-clock`, on 1.4.1; not upstream): the LFOs of Mod and Mod 2 blocks with a division
run on one clock in the audio block. `0x4F 04 <what> [<BPM x 10, hi lo>]`: 1 = beat one is now, 2 = forget it, 0 = neither;
the BPM is played, not stored (`0x4F 00` would write flash 2 s later). Feature bit 7 in the answer to hello (`0x65`, byte 15).
Tremolos and the Pattern Slicer keep to beat one, through part changes too; other effects would click at the jump
and only get the exact speed. Setting Rate by hand (`0x30` ... 0) takes a block off the tempo, as before.

3.22 uses it when the pedal says it has it: it leaves the division on those blocks, sends each song's tempo before
the sound, and has a button type Beat 1. A new song forgets beat one. On other firmware nothing changes.

3.24: the pedal only knows "beat one is now", so anything later than the press is the controller waiting (`esp_timer`):
the average of several presses, and the player's own delay (50 ms by default, NVS `one_late`), because the user likes
the loud part slightly behind the beat. In their two recordings the pulses started about 50 ms after the beat (liked)
and about 50 to 60 ms before it, read off a screenshot; recording latency may be part of both.

## The output limiter (from the source of 1.4.14), 2026-12-25

Since 1.3.60. The last thing in the audio block: after the master volume, the mix of tails and the looper, before the
outputs' own rounding (`limit_clean`, from 0.45 dB below the top). One gain for left and right; attack about 0.1 ms, held
2 ms, release about 65 ms. Off by default, ceiling -1 dB. The user heard clipping at 100% feedback on the Twin Echo and
the page's output level said CLIPPING, so this is where it clips. What a delay's own ceiling does comes earlier.

PARAMS 42 (on from 64) and 43 (ceiling, 0-127 = -12.7 to 0 dB). A change is saved a second later by
`persist_save_header_settings`: only when the pedal runs from its flash (`g_booted_from_flash`), and only the settings
sector, not the presets. Started in RAM it writes nothing and forgets the setting. 3.37 lets these two through
`orl_allowed`, sends them only when they differ from what the pedal said (`0x2D`), and only once the user has set them.

## The input level (from the source of 1.4.14), 2026-12-25

PARAM 25, Input Trim: 0-127 = -15 to +15 dB, 64 = 0 dB, one for the whole pedal. A gain after the two converters are joined
(`hdr_adc_step_aligned`), so it can't cure a guitar that overloads them (about +12 dBu, by OpenRig's figure). The input meter, the
first byte of `0x42`, is measured after it: guitar = meter - trim, and at 127 (0 dB or more) at least that.

It isn't saved by itself: it goes along the next time the pedal saves its settings, and a pedal started in RAM forgets it.
So 3.45 sends it to each pedal that connects, once the user has set it, and follows the pedal after that (a knob on the
pedal can be mapped to it, reported with `0x5D`).

PARAM 46, Input Pad (1.4.6): 6 dB less before the converters. Not used: until 1.4.17 the joining of the two converters judged its
levels as if the pad were off, so medium notes came from the overloaded one. Changing it is saved to flash.

## Another effect in a block while it plays (from the source of 1.4.14), 2026-12-25

For Jam mode: 10 footswitches with a favourite effect each, but 7 free blocks (6 beside the master EQ). All RAM only:

| Message | What it does |
|---|---|
| `0x37 <block> <type>` | `dsp_set_fx_model`: only the type changes. The four settings stay; the further ones go when the category is another. `0x18` does the same with the pedal's own rules and its memory of earlier settings, which we don't want |
| `0x32 <14 blocks>` | The order of the chain. Any order with each block once |
| `0x38 <9> <14 lanes>` | The split, and which path each block is in (0 before, 1 A, 2 B, 3 after) |

3.38 switches the block off, waits 10 ms, then sends type, lane, order and settings, and switches it on last. No preset is
loaded, so the amps play on. At most 2 delays, reverbs, pitch and Mod 1 effects have memory, on or off: a third takes over
the block of one of them (`jam_pick`). A delay's echoes end when its block gets another effect.

**On and off have no fade on the ToneX One.** Upstream compiles its 5 ms crossfade (`FX_CLICKLESS_BLOCKS`) for the full-size
pedal only, "until it is tried on a ToneX One". Our branch `pedal-jam-fade` (local, on `pedal-sweep4`) has it on:
`firmware/updates/pedal-1.4.14-sweep4-fade.orb`. The image was full, so the fade and three other functions moved to the part
that is loaded into ITCM or SDRAM at the start (2.4 KB of ITCM left). Three host tests fail with the fade on, with our moves or
without: they send a pulse in the first millisecond, which the fade mutes. Neither build has been listened to for this yet.

## No live spectrum on busy sounds (from the source of 1.4.14 and a simulation), 2026-12-25

The EQ graph's spectrum and the page's loudness both come from `0x7A`. Since 1.4.5 the pedal works it out in some 60 slices of
under 0.1 ms each (#138), and runs one only while few samples wait for the next audio block (`main.c`, `spec_max_rx`): at most
8 of 12 since the 12-sample blocks, at most 30 of 48 before. A block that takes over three quarters of its time (about 65% with 48
samples) always leaves more waiting, so no slice ever runs and the pedal sends nothing at all. The CPU figure leaves out
the audio conversion, so on the pedal's own display the limit is lower. The sounds measured on the rig showed 64 to 93%.

Our branch `pedal-spectrum` (local, on `pedal-jam-fade`) also runs a slice while 32 of the 48 samples of the output buffer are
filled: `firmware/updates/pedal-1.4.14-sweep4-spectrum.orb`. Simulated: 4 to 14 spectra a second from 96 to 80% load, where the old
rule gives none, and the buffer never below 13 samples, even with slices twice as slow. Not tried on the pedal yet. v1.6.2 (1.4.16) and
v1.6.3-rc.1 (1.4.17) still have the old rule.

From 3.46 on the page's loudness manages with 2 to 3 spectra a second, and says so when the pedal sends none.

## OpenRig v1.6.3-rc.3 (1.4.18) and rc.4 (1.4.19), checked 2026-12-26

From the source (v1.6.3-rc.1 to v1.6.3-rc.4 f6c69be). Not on the pedal yet. What a preset holds is the same, and 3.47 takes both.

- **CPU (#157):** the two changes from our patch are in (`-ffast-math` kept on the three hot functions, blocks that are off
  skipped on both paths), and PR #164's 48-sample output buffer. With that patch 1.4.16 showed 93% on Solo, our daily 1.4.14
  build 88 to 89%. **On the rig 1.4.19 shows about 97% on Solo and whines badly, the
  official file and ours alike;** `pedal-1.4.14-sweep4-spectrum.orb` is clean. It still has 12-sample blocks. Solo has no cabs, so the
  cab's new timing isn't it; the cause isn't found.
- **Another kind of effect in a block (`0x37`) now also puts the block's output level back to 0 dB.** 3.46 and older don't know: an
  effect in Jam mode at the level the one before it had would play at 0 dB. 3.47 always sends the level again.
- **Uploads are checked:** pieces in order, from the first byte, with none too many, or the capture is refused. Ours are.
- New effects: Mod 1 types 5 to 7 (Modern Widener, Haas Widener, Stereo Expander) and EXT type 7 (Doubler). In the controller since 3.50.
- Twin Echo, the glides, the fade on and off and our Drop Tune are in. The second harmony voice (#168) isn't, nor the spectrum on busy
  sounds.

Our branch `rc4-rig` (local, on v1.6.3-rc.4) adds those two: `firmware/updates/pedal-1.4.19-rig.orb`. Two functions of the harmonizer
moved to the ITCM part that is loaded at the start, or the image would be 212 bytes too big. All 77 host tests pass.
`firmware/updates/pedal-1.4.19-official.orb` is OpenRig's own file, for comparing.

**With 48-sample blocks.** 1.4.19 has moved enough to SDRAM that it can be built with them again (`DSP_BLOCK_SIZE=48 CODEC_OSR=1`: 15.8 KB of
DTCM stack left, 12.3 KB needed). `firmware/updates/pedal-1.4.19-rig-48.orb` is `rc4-rig` built that way: blocks of 1 ms and an output
buffer of 3 ms, as 1.4.12 had, so roughly 3 ms more latency than with 12, and the converters at 48 kHz instead of 192. The spectrum's rule covers
these blocks too. All 77 host tests pass. Not on the pedal yet.

**On the rig, 2026-12-26.** 81% on Solo with it. Later that day clicks with the volume pedal, 93% on Sound Tester and 89% on Solo were reported;
read over the network, the pedal was then on its installed 1.3.73 (89% on Solo), which sets the mixer's levels without any glide. Why it had left the
test firmware isn't known: the controller had started it, and still showed its label. The next start failed: the pedal took the restart command but
didn't come back on USB. The controller's internal memory had been down to 123 bytes free, a possible cause, not proven.
1.4.19 glides the mixer's levels and a NAM's Output in one stage of 2.6 ms; `rc4-rig` now has our two stages of 8 ms (`dsp_volume_step`): ticks
22 dB lower in `test_volume_pedal`. `firmware/updates/pedal-1.4.19-rig-48b.orb`; 78 host tests pass. Not on the pedal yet.

**Why it left the test firmware: Twin Echo with 48-sample blocks.** Reproduced over the network on 2026-12-26: choosing Sound Tester (Twin Echo)
restarted the pedal within half a second, into 1.3.73. `twin_head` in `fx_twin.c` copies a block and the swing into 40 samples of stack; with 48 it
needs at least 54 and up to 92. The official 12-sample build needs 28 and is fine. The host tests missed it because `test_twin_echo` sets its own
length of 12. Fixed in `rc4-rig`, with `test_every_effect` (it fails on the old code): 79 host tests pass. `pedal-1.4.19-rig-48.orb` and
`-48b.orb` have the bug: don't use them. `firmware/updates/pedal-1.4.19-rig-48c.orb` has the fix, not on the pedal yet.

**`pedal-1.4.19-rig-48c.orb` on the rig, 2026-12-26:** three rounds between Sound Tester and Solo over the network, no restart. CPU 73% on Sound
Tester, 81 to 82% on Solo, 85% for a moment at some changes. The user: "all seems good".

## Both block sizes in one firmware (OpenRig's pull request 176, 1.4.20), checked 2026-12-26

From the source (9b0fe0c, then 2371f03, on v1.6.3-rc.5) and its host tests. Upstream plans it for v1.6.3-rc.6.
v1.6.3-rc.5 as released is 1.4.20 too and doesn't have it, so the version says nothing: the controller asks.

- **Audio mode:** `0x6B 0A 00` asks, `0x6B 0A 01 <mode> <save>` sets it. Answer `0x53 0A <mode> <samples> <oversampling> <buffer lo, hi> <modes it has>
  <saved>`. Mode 0, Low Latency: 12 samples, converters at 192 kHz, a buffer of 1 ms. 1, High Headroom: 48 samples, 48 kHz, 3 ms.
- **Flash:** without the last byte, or with 1, the pedal's settings are written to flash. The controller always sends 0, and `orl_allowed` refuses
  the rest. A pedal started again is back in its saved mode (Low Latency unless OpenRig's app saved another), so ours is sent at each connection.
- It answers BUSY while a preset change runs, and the controller tries again. Any other firmware answers with an error: "can't choose".
- **The wideners and the Doubler (1.4.18)** have state for every block, so no limit; choruses, flangers and the vibrato stay at two. They have no
  speed to follow the tempo. The Haas Widener takes the left input for one side and the right for the other. The Expander is a mid/side matrix
  without delay; above 100% it turns what both sides share down (0.7 dB at 200%). The Doubler and the amps take left and right together.

Our branch `rc5-modes` (local) is that pull request with the second harmony voice, the spectrum on busy sounds and the two-stage volume glide.
80 of 80 host tests pass. `firmware/updates/pedal-1.4.20-modes2.orb`. It needs controller 3.50.
2371f03 answers upstream's review: a mode change now puts the converter to sleep before its clocks stop, and waits for the running transfer to end.
The messages are the same. `pedal-1.4.20-modes.orb` is from before it: don't use it. 

**On the rig, 2026-12-26** (`-modes2.orb`, controller 3.50): works, and switches between the modes. High Headroom: 83% on Solo and it sounds good (the
48-sample build of 1.4.19, `-48c.orb`: 81 to 82%). Low Latency whines on Solo, as the 12-sample builds of 1.4.19 did.

## A sitar from the guitar's own string (2026-12-28)

Branch `sitar-mode` (local, on `rc5-modes`): String Resonator voicing 6, `fw/sitar.h`. The prototype is `tools/match/sitar.c`, fitted to the sitar of a
1974 record and picked by ear. `firmware/updates/pedal-1.4.20-sitar.orb`, reports 1.4.20; controller 3.53 names its knobs. Not on the pedal yet: its CPU
cost is not known.

- The record's buzz is a peak near harmonic 12 of whatever note is played, again near 24, with dips between: an echo of 1/12 of the cycle.
- A distorted pulse per cycle has the same harmonics and sounds like a fuzz. A delay that the string's own swing moves (a sitar's flat bridge) doesn't,
  up to about 13 samples of it; at three times that it starts to.
- The pedal's tuner takes about 100 ms for a new note. The sitar searches by itself every 5 ms and has it in about 20.

## One pickup made to sound like another (2026-12-30)

Branch `pickup-revoice` (local, on `sitar-mode`): Acoustic Sim type 6, `fw/pickup.h`. The model is `tools/match/pickup.py`; `pickup_clips.py` plays
recordings through it and OpenRig's own amp models. `firmware/updates/pedal-1.4.20-pickup.orb`, reports 1.4.20, has the Sitar too; controller 3.60 shows
both choices. Not on the pedal yet.

- Three biquads and a gain: the coil's resonance and the window of string it senses, both target over source, and Body. Its state fits in the acoustic
  slot, so it takes no OCRAM, ITCM or DTCM (the first is full). As many of them as there are blocks.
- A Strat as a P-90: the peak goes from 4.3 to 2.7 kHz, 12 dB less at 5 kHz and up, 4 dB louder. The low mids stay as they were.
- The pedal's code is within -56 dB of the model for all 256 pairs. Only the Strat, P-90 and PAF inductances are from published ranges.
- A hot humbucker as a Strat needs up to 20 dB more treble, and its hiss comes up with it.
