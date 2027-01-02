# The controller's web page

`index.html` is the page, `editor.js` the sound editor, `extras.js` its settings outside a block's four knobs
(the 4-tap delay's taps, wet cuts, Kill Dry, ducking, the gate's key, EQ bands and cuts, Freeze motion, the
Shimmer Plate's interval),
`presets.js` favourite effects and amp presets, `moves.js` what the expression pedals move in a sound, `jam.js` the jam boards,
`desk.js` its layout on a wide window with a mouse (with the drafts and the master EQ), `songs.js` the songs in that layout's left column, `import.js` turns files into
what the pedal stores, and `effects.js` is the list of effects, made from
OpenRig's catalogue by `tools/gen_fx_names.py`. They are built into the firmware, so a change needs a new
build.

Work on it without the controller: `python web/dev.py`, then open http://localhost:8000 (code 123456).
`dev.py` copies the API of `firmware/main/web.c`, which is where the API is defined. Keep the two alike.

Test it in Edge, with pictures in `web/out`:

```
tools\probe\.venv\Scripts\python.exe -m pytest -q web
```

How it works:

- A device trades the six digits on the screen for a key, and sends that as `X-Key` with every request.
- The page loads the whole library with its revision number and sends the whole library back. If the
  controller changed it meanwhile, it refuses (409) and the page loads the newer one.
- A part's `tone` is a sound's id, left out to follow the sound for its kind (`roles`), or 65535 (`NO_SOUND`,
  `TONE_NONE` in `rig_song.h`) for no sound yet. `order` in the library is the sounds' ids as the player sorted them;
  the controller sends `tones` in that order, those not in it last.
- The sound editor works on the preset's raw bytes as the pedal stores them, and sends the whole sound
  with every change. The controller (`stage_edit_*` in `stage.c`) checks it, then changes the playing
  sound directly where it can (settings, on/off, path levels, and with `orl_live_settings` the EQ bands and
  cuts, wet cuts and flags, ducking, motion, the Shimmer Plate's interval and the 4-tap units), or loads
  another slot and fades over. `/api/now` says which firmware the pedal runs ("" while not connected); the
  editor warns when a Shimmer Plate, one of OpenRig 1.6's effects or a setting of its own needs a newer one. `temp` is the pedal's processor temperature in °C (from 1.3.81
  on, else 0), shown beside the CPU: orange from 75, red from 85, as in OpenRig.
- What an expression pedal moves (`moves.js`, since 3.56) goes along with the sound as `mv`: up to 16 x `[pedal 1 or 2, block, type,
  field, heel, toe]`, `tone_move_t` in `rig_tone.h`; the fields are those of `rig_ctl.h`. Left out, the controller keeps what the
  sound has. The volume and the wah stay in `exp`. `controlsIn` lists what can be moved in a block, the same as `ctl_sweeps` in
  `rig_ctl.c` (a test compares them). A new slider of a sound needs an entry there and `movable(row, block, field)` around it, for
  the right-click. A block that gets another type takes along the controls that type has by the same name (`tidyMoves`).
- The songs beside the sounds (`songs.js`, since 3.51): a click sends `POST /api/play`, then opens the part's sound with
  `from: {song, part, side: true}`, heard as any open sound. One click at a time, and only the last one counts (`openPart`).
  A right click
  on a song opens a panel with its name, tempo and footswitches (`songPanel`, since 3.58), on a part a small menu with its name and
  sound (`partMenu`). They are outside `main`: `load` draws them again too (`drawMenu`). They share
  `songSwitches`, `songTempo`, `soundChoice` and `cutChoice` with the song's page.
- Parts are on a song's buttons in their order (`fitButtons`), except where the player chose something else. When they are
  dragged, removed or added, the save says so: `&moved=<song>.<old places in the new order>`, like `12.201` (9 = a new part,
  several songs with commas). The part that plays then goes on at its new place, without a change of sound.
- The EQ's curve is worked out in the page the way the pedal's `fx.c` does it (RBJ biquads at 48 kHz, the tone
  stacks' one-pole crossovers, each EQ's own cuts), so it shows what is played, not an approximation.
- OpenRig 1.6's settings are the 72 bytes from 695 (`AT.fxx`, `AT.vol`, `AT.ext` in `extras.js`; the layout is in
  `orl_preset.h`): flags, the looper's place (kept, no control for it), an output level per block and four further settings
  per block. 0 is the default of each.
- The Twin Echo goes by a number the Gate doesn't use (11): `catOf` and `subOf` in `editor.js` make it Delay type 8. `twin` in
  `/api/now` says whether the pedal has it; without it the pedal gets the Modulated Delay and the editor says so.
- Each EQ's own bands and cuts are 35 bytes per block from byte 275 (`orl_preset.h`). While a sound is open every band
  EQ has its bands there (`spreadEqs`); what is sent and kept is tidied as the controller does it (`tidyEqs`).
- The Dynamic EQ (`dyneq.js`, since 3.49) has 4 bands of 8 bytes per block from byte 767 (`AT.dyn`): frequency, Q, gain,
  range, threshold, attack, release, on + knee, as the pedal's `0x57` takes them. All zeros mean its usual bands, so a sound
  without a changed Dynamic EQ is kept in the older, shorter file. The graph works the response out as the pedal's `dyneq.c`
  does: soft (grey), as far as it can go (dashed) and now. For "now" the page adds `&dyn=<block>` to `/api/meters`, and
  `d` in the answer has each band's gain (64 + 2 x dB; left out while not known). Its live spectrum is off until turned on (kept
  apart from the EQs', `dynspectrum`), as that pauses the loudness. Before pedal firmware 1.3.73 all of them play one set.
- Behind the EQ's curve, the live spectrum of what goes into the block (grey) and comes out (blue): the page asks
  `/api/spectrum?block=` about 10 times a second while an EQ shows and its sound plays; the controller asks the pedal
  (`0x53 <block>`, again each second, so the pedal stops 3 s after the page does) and keeps its last frames
  (`orl_spectrum`). Off / Input / Output / Both is kept in that browser.
- The master EQ (`desk.js`) uses the same graph through an EQ source (`soundEq` in `extras.js`, `masterSrc` in
  `desk.js`). `/api/now` gives it as `eq`, `master_eq_t` in hex (`rig_tone.h`: the pedal's band set, then the
  low and high cut and their slopes), with `eqFits` and `eqBlock`, where it plays (its spectrum); the page sends
  the whole of it back as the body of `POST /api/master`, the newest one at a time. `eqOn` false: switched off to
  compare (plays as if flat, the settings kept); the body `on` or `off` switches it.
- The Output tile opens the pedal's output limiter (`outPanel` in `desk.js`): `limiter` in `/api/now`, `[on, ceiling]` with
  the ceiling in steps of 0.1 dB (127 = 0 dB) or `null` when not known, changed at once by `POST /api/limiter?on=&ceil=`.
  Until it is set here the controller leaves the pedal's own setting alone; then every pedal that connects gets it.
- The Input tile opens the pedal's Input Trim (`inPanel` in `desk.js`, since 3.45): `trim` in `/api/now`, 0-127 with 64 = 0 dB
  (-15 to +15 dB) or `null` when not known, changed at once by `POST /api/trim?v=`. Kept like the limiter. The input meter is
  measured after it, so `inputSays` takes it off again to tell a high setting from a guitar that is too loud by itself, as
  `orl_input` does on the controller.
- **More** is cards (`card`) in two columns. What needs explaining is behind a "?" (`about`): hover, tap or Tab to it.
- The pedal's audio mode (`modeBox` in `index.html`, on **More**, since 3.50): `mode` in `/api/now`, `[ours, the pedal's]`, each 0 = Low
  Latency, 1 = High Headroom. -1: not chosen here, or no pedal that can choose. Changed by `POST /api/mode?v=`; the
  pedal follows within a second.
- The wideners, the Stereo Expander and the Attack Doubler (`widens` in `extras.js`, since 3.50) need pedal firmware 1.4.18. They
  don't follow the tempo and have no limit (`limitOf`), so a kind whose first type is full starts with the first that fits (`firstOf`).
- How long after Beat 1 tremolos start (`viewLate`, on the page of a song with that switch) is one setting for all
  songs: `oneLate` in `/api/now`, changed at once by `POST /api/late?ms=` (0 to 150).
- The 4-tap timeline snaps a dragged tap to note values (Alt places it between them). A tap is a note of the
  song's tempo or a fixed number of milliseconds. The pedal keeps the first as a share of the block's Time, so the page
  looks after Time itself (`writeUnit` in `extras.js`): a 1/4, or a 1/2 when a tap is longer than that. There is no Time
  control for a 4-tap.
- A sound opened by itself: the tempo field is the sound's own BPM (`bpm` in `/api/edit`, 0 = none, `bpm_x10` in
  `tone_t`), changed and saved like its settings, and heard while it is edited (`own`). Without one it plays at the
  song's. Songs and parts never use it. `/api/now` then gives `tempo` as "sound".
- A sound opened from a song part: the field sets the tempo the pedal plays at (`/api/tempo`, `stage_tempo`) until another song
  starts, as if it were the song's own (a tapped tempo also moves delays set by hand; this doesn't). It never
  changes the song: only the song page does, since a sound can be used by many songs.
- On a wide window, a sound left with unsaved changes stays in that browser as a draft (`localStorage`). The
  controller only knows the sound that is open.
- The level meters ask `/api/meters` about 10 times a second, only while a sound is open on a wide window, playing, and
  the window is visible. The pedal sends its levels over USB 25 times a second anyway; the controller keeps the
  last 2.5 s, so no peak is missed. Delay and reverb are measured after the pedal's volume when it can be put before them.
  A compressor's panel shows what it does to the level (out against in, turned down or lifted, ±24 dB) and its
  levels in and out, as OpenRig's compressor card does; the pedal sends these in the same message.
- The level column beside the chain (`desk.js`): **Audition** sends `solo` (1 = path A, 2 = path B) with the sound;
  the controller (`tweaked` in `stage.c`) gives only what the pedal plays that path alone (Blend) in the centre, so
  Save, the draft and Undo keep the mixer as it is. **Left and right** is each path's end (the pedal's level after its
  last block) times its mixer gain, worked out as the pedal's merge does it. **Loudness** comes from the pedal's
  analyser, the one the EQ graph uses: `/api/meters?spec=<block>&ss=<n>` also asks the pedal for that block and
  returns each 43 ms frame's energy, K-weighted by the controller as LUFS does (`orl_spectrum_kdb`). The page moves
  the analyser between the ends of path A and B, the first block after the mixer (its input) and the last block on,
  0.4 s each (up to 2 s while a busy pedal has sent less than two frames), and gates the frames as LUFS does. The whole sound's loudness adds the two paths' left and right
  shares, with what they have in common taken from what the mixer measures. Everything is taken before the pedal's
  volume (`now.volume`, `volume_before_time_fx`), so sounds compare whatever the volume knob does. While an EQ shows
  its live spectrum, the analyser is the graph's: the loudness says
  "Paused", forgets what it had, and has a button that turns the spectrum off (`loudWaits`).
  The amount beside **Raise both amps** (`advise`) is taken from the loudness only while the peaks are within 6 dB of the
  highest, so a chord that rings out doesn't ask for more, and stays until the sound changes. `turnAll` stops both amps
  where the first reaches its end.
- An amp preset is a sound with `amp: 1` in `tones` (`amp` in `tone_t`, since 3.39): amps, cabs, gate, EQs and the mixer
  only (`tone_amps_only`; the controller refuses anything else). It opens in the sound editor, which hides its unused blocks
  (`hidden`), and is never offered for a song part. A sound and an amp preset may have the same name.
- "Save these amps as a preset" keeps the gate and the EQs that are on (`ampsOf`). Loading one (`withAmps`) puts them in the
  place of the sound's own; every other effect that is on keeps its block and its side of the amps. When no block is empty,
  an EQ takes the block of an effect that is off, and the page says which.
- Favourites are `favs` in the library: `{id, name, m, p, ext, own, vol, div, before}`, `fav_t` in `rig_jam.h`; what is 0 is
  left out. `own` is an EQ's 35 bytes (bands and cuts) or a 4-tap's 21 (its unit without the block), or a Dynamic EQ's 32. `wide` (since 3.42) is
  what a sound has once for all its delays or reverbs: low cut, 127 - high cut, ducking for a delay; the cuts and Shimmer's
  interval for a reverb; Freeze's motion. Loading the favourite sets it for the sound. Kill Dry isn't in it. The controller drops entries the pedal can't
  play, and keeps its own when a page sends no `favs` (one that was open since before 3.39).
- Both are copies: changing one doesn't change the sounds it was used in.
- Jam boards are `boards` in the library, since 3.40: `{id, name, amp, sw, exp}`, `board_t` in `rig_jam.h`. `sw` is `[job,
  favourite]` for each of the ten switches, in the order of `foot.h` (the player's numbers 1 to 10 are `JAM_NUMBER` in
  `rig_jam.c` and `FLOOR` in `jam.js`); `exp` is `[job, favourite, control, heel, toe]` for each
  pedal; control 0-3 are the main settings, 4-7 the further ones and 8 the output level (since 3.42). They only refer to favourites and amp presets, so a change to one is heard on every board. As with favourites, the
  controller keeps its own when a page sends none. `POST /api/jam?board=<id>` starts Jam mode (0 = the first board, -1 = back
  to the song); while it is on, `now` has `jam: {board, name, amp}`.
- Files are converted in the browser, to the same bytes as OpenRig 1.4.96 makes. The controller names a
  capture by a hash of those bytes, so the same one is stored once. It checks size, name and numbers
  again before it keeps one.
- A backup is one JSON file with every file of the library. Restored files wait beside the old ones and
  take over at the next start, so a power cut can't leave half of each.
