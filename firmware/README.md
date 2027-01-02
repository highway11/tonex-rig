# Controller firmware

Waveshare ESP32-S3-Touch-LCD-4.3B, SX1509 footswitch board, ToneX One running OpenRig firmware 1.3.60, 1.3.68, 1.3.73, 1.3.75,
1.3.81, 1.3.83, 1.4.1, 1.4.2, 1.4.4, 1.4.5, 1.4.7, 1.4.8, 1.4.9, 1.4.11, 1.4.12, 1.4.14, 1.4.16, 1.4.17, 1.4.18, 1.4.19 or 1.4.20 (OpenRig v1.4.96, v1.5.11,
v1.5.15, v1.5.16, v1.5.20-rc.1, v1.5.20, v1.6.0-rc.2, -rc.4, -rc.6, -rc.8, -rc.10, -rc.11, -rc.12, -rc.14, -rc.15 or
-rc.17 (also v1.6.0), v1.6.2 or v1.6.3-rc.1, -rc.3, -rc.4 or -rc.5; 1.3.75 and 1.3.81 from 3.16 on, 1.3.83 and 1.4.1 from 3.20 on, 1.4.2 to 1.4.5 from 3.26 on, 1.4.7 to 1.4.9 from
3.27 on, 1.4.11 to 1.4.14 from 3.30 on, 1.4.16 and 1.4.17 from 3.33 on, 1.4.18 and 1.4.19 from 3.47 on, 1.4.20 from 3.50 on). With any other version songs are off. 1.4.14 runs the ToneX One's audio in
smaller blocks and stutters on high-CPU sounds; 1.4.12 is the one to use until 1.4.16 has been tried on the rig (see [pedal findings](../docs/pedal-findings.md)).

Plays songs. Each song has up to 6 parts, a tempo and 6 buttons (part, effect on/off,
effect while held, tap tempo). The controller keeps the pedal's 16 presets in RAM loaded with the
current, next and previous song. It never writes presets to the pedal's flash: switching the pedal off and on
brings its own back.

- PREV / NEXT change song. Hold PREV for the song list, hold NEXT for the tuner (any switch leaves it).
- **Standby** is the tuner: while it is on and muted (OpenRig's default) the pedal skips all amps and effects. After
  5 minutes without a string the screen's backlight goes off. Any footswitch or a touch leaves the tuner and lights it.
- **Expression pedals** (up to two, on an ADS1115 at I2C address 0x48 beside the SX1509: A on A0, B on A1) move what the
  sound says: nothing, the volume (heel silent, toe the sound's own level) or a CryBaby Wah. The volume comes after the
  amps and before delay and reverb, which ring on: with two paths it is the mixer's levels A and B together, otherwise, or
  with a delay, reverb or freeze inside a path, the amps' Output. It has three curves (half way: -12, -18 or -6 dB). Set it in
  the web page's sound editor. The wah itself goes on and off like any effect.
  - From 3.56 a pedal can also move **any slider** of any amp, cab or effect, or of the mixer, and several at once: a delay's mix
    and a reverb's together, for example. Each has its own value with the heel down and with the toe down (either can be the higher
    one). Up to 16 in a sound, for both pedals together, besides the volume or the wah. On a computer, right-click a slider in the
    sound editor; or use the **Pedal A** and **Pedal B** buttons above the chain, on a phone the cards at the end of the page.
  - Not on a pedal: switches and lists of choices, a time or speed that follows the tempo, a 4-tap delay's times, a Dynamic EQ's knee.
    With more than two on the move each one gets its steps a little less often, as the pedal takes only so many messages.
  - From 3.57 the stage screen shows it: each pedal with what it moves, from heel to toe, and a bar for where it is. It takes a
    square that does nothing: an empty one, the one at the bottom right first, or else a switch for an effect the sound doesn't have. If
    every square does something it isn't shown; set one to **Nothing** with **Edit** to make room. Grey: that pedal isn't plugged in.
  - A sound that uses this can't be read by a controller version before 3.56: back up before going back. Other sounds can.
- **Expression pedals, wiring**: each pedal's pot needs 1k to 3.3 V and 1k
  to ground, and 1M from its input to ground: without that, an unplugged pedal sends random positions. Unplugged, the
  sound plays with its own settings. **Menu > Expression pedals: test** shows what they send. Pedal
  firmware before 1.4.16 doesn't glide between the steps: there a moving wah or volume clicks.
- **Twin Echo**, OpenRig 1.6.2's delay, needs pedal firmware 1.4.16 (or a test build that says it has it). Any other
  pedal gets the Modulated Delay instead.
- **Amp presets and favorites** (from 3.39, web page): a pair of amps with cabs, gate, EQs and mix, and single effects with
  their settings, to load into any sound. Both are for Jam mode too. Going back to a version before 3.39 shows amp
  presets among the sounds, and drops the favorites at its first change to a song: save a backup first. Going back to one before
  3.40 drops the jam boards the same way.
- **Ten footswitches** (from 3.38): two extra ones on any free SX1509 input, for Jam mode; they do nothing in
  songs. Teach them with **Menu > Learn the two extra footswitches**, which leaves the other eight as they are. A board
  with eight is done after eight: press **Done**.
- **Jam mode** (from 3.40; **Menu > Jam mode**, back with **Song mode**): no songs, but a jam board that says what each of
  the ten footswitches does: a favorite effect on or off, the next or previous amp preset, tap tempo, the tuner. The screen
  shows the switches as they are on the floor, the two expression pedals, and the pedal's CPU load. A pedal can move one
  control of an effect or of the amps, the blend of the two amps, the volume or a wah. Boards are made on the web page
  (**Jam**) or, from 3.41, on the screen, up to 20; without one, the first eight favorites are on switches 1 to 8. Effects stay as
  they are when the amps change.
  - **Chain** (from 3.43) shows the signal chain instead of the tiles, and **Tiles** goes back; the choice is kept. It has the amp
    preset's number and name, the amps' input, their blend and the pedals as bars, and every effect of the board at its place
    before or after the amps, with the two paths side by side. An effect the pedal hasn't loaded is dimmer. The number on an
    effect is its footswitch: 1 to 4 are the front row from left to right, 5 to 8 the row behind it, 9 and 10 the two extra
    ones. Tap an effect to switch it, hold it for its page; tap an amp, a cab, an EQ or a bar for its settings.
  - **Edit** (from 3.41): tap a tile to adjust its effect or to change what the switch does, **Amps** for the amp preset, **Pedal
    A / B** for what a pedal moves. Holding a tile opens its page without Edit. A new effect can be made there too. Changes to an
    effect or to the amps are heard at once and marked with a `*`; **Save** keeps them for every board that has it, **Save as
    new** makes another favorite or preset. Not saved, they are gone with the next board or song. The board's name at the
    top opens the list of boards, to make, rename, copy or delete one.
  - From 3.42 a page has every control its effect has, also an EQ's bands and the 4-tap delay's taps: tall bars, to drag up or
    down anywhere on them. What doesn't fit side by side is under tabs. An expression pedal can move those further
    settings and the output level too, if the pedal's firmware has them. Kill Dry, Fine mix and the split's Unity are set once
    for a whole sound, so a favorite doesn't have them.
    From 3.43 the values are what the pedal makes of them, on the web page too: semitones, dB, ms, Hz, ratios. A percentage
    is left where the pedal has no unit.
  - **Save** (from 3.44) keeps all that plays as one sound, with the name you type, to use in songs or change on the web page:
    the amps, the effects of the board that are loaded, on or off, with the changes that aren't saved, and the tempo. A pedal that
    has the volume or a wah has it in the sound too, and from 3.56 also one that moves a control, with the same heel and toe. (Only
    a 4-tap delay's Time stays where the pedal is at that moment.) The master EQ isn't part of it: that is on every sound. It is a copy: Jam mode goes
    on as it was, and later changes to a favorite or an amp preset don't reach it.
  - An effect that isn't loaded is put into a free block at the press. The pedal has memory for two delays, two reverbs, two
    pitch effects and so on: a third one replaces the one switched on longest ago.
  - A press that would take the pedal over 95% CPU is refused, with a message. The guess is OpenRig's table of what each block
    costs, corrected by what the pedal says. If the pedal still gets to 97%, the last press is undone.
  - It works with any pedal firmware listed above. With 1.4.14 as released an effect can click a little when it goes on;
    the test build `sweep4-fade` of it fades effects in and out.
- **Hold a button on the screen** to adjust that part or effect: from 3.42 with every control it has. You hear it at once; it
  is kept only when you choose this part, the whole song, or everywhere the sound is used. From 3.41 its page can also save an effect
  as a favorite, and the list of the part's settings its amps as an amp preset, for Jam mode.
- **Input level** (from 3.45; **Menu > Input level**): the pedal's Input Trim, -15 to +15 dB on every sound, for guitars that are
  louder or softer than the one the sounds were made with. The meter shows the guitar after it, with the highest peak since the
  last change. Orange: the setting is too high. Red: the guitar overloads the pedal's input by itself, which only turning down
  before the pedal helps. Until it is set here, the pedal keeps its own; then every pedal that connects gets it. A knob on the
  pedal that is mapped to it changes it here too. It is on the web page as well (the **Input** tile of the sound editor).
- **Sitar** (from 3.53; needs a pedal test build): the String Resonator with its chord at **Sitar** makes an electric sitar from the
  guitar's own string. Its knobs are then Buzz, Strings (others that ring along, tuned to **Key**), Tone and Mix. Put it before the amp;
  it is for single notes.
- **Pickup** (from 3.60; needs a pedal test build): **Acoustic Sim > Pickup** makes the pickup you play sound like another. Choose yours and
  what it becomes, out of 16; Amount goes from one to the other, Peak is how much the new one's treble peak stands out, and Body lifts the
  low mids, which no pickup does by itself. A hotter pickup is louder too, so the amp breaks up more. Put it first, or right after the gate.
- **Latency** (from 3.50; **Menu > Latency**, or **More** on the web page): how much sound the pedal works on at a time. **Low
  Latency** (12 samples) answers quickest; **High Headroom** (48) takes less CPU, so more effects fit, and is about 3 ms later. It
  needs pedal firmware with both, a test build for now (OpenRig's pull request 176); the page says so when the pedal can't. The
  sound stops for about 0.1 s while it changes. The choice is kept here, not in the pedal's flash, and set on every pedal that
  connects. Until you choose, the pedal keeps its own.
- **Menu**: setlists, songs, volume and EQ, input level, latency, tuner, sounds (copy the pedal's presets here), footswitch
  order, update from a PC.
- **Edit**: tap a button to change what it does or which sound a part uses.

The master volume is the pedal's own volume knob. The master EQ is OpenRig's Param EQ 5/10 with 5 bands,
its level and its own low and high cut, at the very end of every sound. It borrows an effect block that the
part leaves off and that none of the song's buttons switch, and is off while flat; the pedal only works on
the bands that boost or cut. Pedal firmware before 1.3.77 keeps one set of bands per sound, so there the master
EQ steps aside in a part whose own parametric or graphic EQ can play; from 1.3.77 on both play. Its cuts are its own on pedal firmware 1.3.68 and later
(1.3.60 shares the cuts between all EQs: there it also steps aside where another EQ plays and either one
has cuts). On the touchscreen: the five gains; on the web page (wide layout, Master EQ): everything, on a
curve with the live spectrum. Both have an on/off switch to compare: off, it plays as if flat (so switching
never reloads the sound) and the settings stay; kept over a restart (NVS `master_off`).

## WiFi and the web page

**Menu > WiFi and web page > Turn on.** The controller makes its own WiFi; the two QR codes on the screen
join it and open the page. On the page, **More > Home WiFi** connects it to your home network instead
(then also `http://tonex.local`). If home isn't in reach, its own WiFi comes back after 20 seconds.
WiFi stays on or off over a restart, except after a crash: then it stays off until the next start.

The page edits songs, parts, buttons and setlists, names and deletes sounds, saves and restores a
backup, and installs updates: **More > Choose an update**, then `firmware/build/tonex_rig.bin`. A new
version that doesn't run properly, or can't get its WiFi working, is replaced by the old one by itself.

On a wide window with a mouse, **Sounds** can list the songs on the left (from 3.51; **Songs** above the list, and the
browser remembers it). A click on a song plays it on the controller and the pedal and shows its parts, a click on a part
plays that one, and its sound opens beside it. Up and down go to the next part. Unsaved changes are heard there too. A right
click on a song opens a panel with its name, tempo and footswitches, new parts, duplicate and delete (one panel from 3.58); on a
part a small menu with its name, sound, place and tails. From 3.52 a part can be dragged to another place in its song. From 3.55 the line beside the list can be
dragged to make it wider (a double-click takes it back); the browser remembers the width.

From 3.52 the footswitches go by the order of a song's parts: the first three parts are on the front row from left to
right, a fourth and more on the row behind it. From 3.58 that is all of the standard layout: the other switches do nothing
until you give them something (before, they had the tap tempo, the Delay and Mod 2). Adding, moving and
removing parts changes them along. A switch you gave something else keeps it, and the part goes to the next one that is
free. If none is, the page says so.

**Edit** beside a sound or a part opens the sound editor: effects and their settings, amps and cabs, the
order of the chain (drag), one or two paths. You hear every change; nothing is kept until **Save**. From a
part, **Save for this part only** makes a new sound, so the other parts that share the old one don't
change. Pressing any part switch goes back to the song's real sounds, **Hear it** returns to the edited
one. The EQ shows the curve the pedal plays: drag a parametric band's handle for its frequency and gain,
turn the mouse wheel over it for its width (Q); a graphic EQ has a slider per band. Every EQ in a sound keeps
its own bands and its own low and high cut (cuts for three EQs besides the one a new sound has). Separate bands
are heard from pedal firmware 1.3.77 on; before that the pedal plays one EQ's bands in all of them. Behind the curve, the
live spectrum of what goes into and comes out of the EQ while you play. On a wide screen a compressor
shows how much it turns your level down or lifts it, and its levels in and out. Not here yet, so still in OpenRig:
cab microphones.

The **Dynamic EQ** (under Extended FX, pedal firmware 1.3.68 or later) has four bands that each turn their own range down
or up, but only while that range is loud: to hold back the thump of palm mutes, or harsh highs when you dig in. **Start from** has
OpenRig's three ready-made settings. On the curve, drag a band's dot for its frequency and gain and its arrow for how far
it moves; the thick line shows what it does while you play. The touchscreen has its three main controls: Amount, Level and
Threshold. From pedal firmware 1.3.73 on each Dynamic EQ in a sound has its own bands. A controller older than 3.49 can't open
a sound whose bands were changed.

**Wider stereo** (from 3.50, pedal firmware 1.4.18 or later; an older one leaves them out). Under Mod 1: the **Modern** and the
**Classic Haas Widener** make a mono sound wide with a very short delay on one side, so put them after the amps. The **Stereo
Expander** changes how wide a sound is that is stereo already, 0 to 300%: put it after stereo delays, reverbs or two amps. A sound
that is the same left and right only gets a little quieter from it. Under Extended FX: the **Attack Doubler**, a second guitar
3 to 20 ms behind the first. As many of them as there are free blocks. A controller older than 3.50 can't open a sound with them.

On a wide screen a **Levels** column stays beside the chain. **Audition** plays one amp alone, in the centre, while
you dial it in; **Both** brings the mixer back, and the sound is saved with the mixer as it was. **Left and right**
shows each amp's path as it leaves the mixer: its highest level over the last few seconds (**Memory**) and its
loudness, which amp is louder, and a button that turns the louder amp's Output (or Level) down by that much.
**Loudness** is the whole sound's, in LUFS, measured before the pedal's volume: set a **Target** (or **Use this
sound's**), then play the same thing on each sound and press **Raise both amps** (or Lower) to match it. The list
beside the button follows what is measured, half a dB at a time. It stays when you stop playing and while the mouse is
on it. Pick another amount there to use that instead; **Auto** follows again, and so does the next sound.

A song part can have **No sound yet**: on stage, the sound that played before it plays on. The song list and the
setlists show which songs have such parts. Deleting a sound (**Delete** beside its name on a wide screen, or the
list under **Sounds**) leaves every part that played it without one. **Sounds > Take sounds off song parts** does
that for many parts at once, without deleting a sound. On a wide screen, drag the sounds on the left to sort them;
the touchscreen lists them in the same order.

**Cut the delay and reverb tails when switching here** (on a part): normally the echoes and reverb of what played
before ring on into the new part (OpenRig's Trails), and meanwhile the pedal runs both. After a sound with long
tails, a heavy one can then go over 100% CPU and stutter until they die away. With this on, the old tails stop at
the change. The controller sets the pedal's Trails before each change, in RAM only: off for these parts, on for the
others. While such a part plays, turning a delay off also cuts its echoes.

**Sounds > Add files** (or drop files on the page) takes amp captures (`.nam`, A2 only), cab recordings
(`.wav`) and OpenRig's exports (`.txpreset`, `.txsetlist`, `.txbackup`). The page converts them, says why
a file can't be used, and lists what is stored, with rename and delete. They stay on the controller and
are part of a backup; the pedal gets them when a song needs them. In the sound editor, **Load a capture**
and **Load a cab recording** do the same for the block you are in. A capture that tells how loud it is
sets the amp's Level, as OpenRig's level match does. Cab recordings are cut to the pedal's standard
length (1024 samples); the full length (2048) works only in Cab 1, with Cab 2 off.

A device needs the code from the screen once. **Sign out all devices** makes every code and key invalid.

A new controller starts with the library built into the firmware (see "Starting library").

## Build

ESP-IDF 6.0.2 in `C:\esp\v6.0.2`. From a command prompt in this folder:

```
C:\esp\v6.0.2\export.bat
idf.py build
idf.py -p COMx flash monitor
```

The 4.3B has **one** USB-C port, used for flashing and for the pedal. Once this firmware is running it
owns that port, so the PC can't see the board. To flash again:

1. Disconnect the 9 V supply and the pedal.
2. Hold **BOOT**, plug the board into the PC, release BOOT. It appears as a USB serial port.
   **Menu > Update from a PC** does the same without reaching BOOT. Or update over WiFi, with no cable.
3. Flash (`flash.ps1` waits for the board and does it), then unplug. Connect the pedal and power the board from 9 V at the screw terminals.

Log messages reach the PC only for the first few seconds, until the pedal link starts.

To make `flash.ps1` write only to your own board, put its MAC address (esptool prints it) in
`board-mac.txt` beside the script. `-Idf <folder>` points it at another ESP-IDF install.

### Back up the board first

Before the first install, save everything that is on the board (16 MB) so you can go back. In download mode:

```
python -m esptool --chip esp32s3 -p COMx read-flash 0 0x1000000 flash-before.bin
python -m esptool --chip esp32s3 -p COMx write-flash 0 flash-before.bin      (to go back)
```

## Test the protocol code on the PC

```
cd components\openrig_link
..\..\..\tools\probe\.venv\Scripts\python.exe -m ziglang cc -std=c11 -Iinclude test/test_codec.c orl_codec.c -o %TEMP%\t.exe && %TEMP%\t.exe
```

The song, tone and slot logic: from `tools/tests`, `..\probe\.venv\Scripts\python.exe -m pytest -q .`

The whole app against a simulated pedal, with pictures of each screen in `tools/sim/out` (takes a few
minutes; the simulated pedal's timing isn't the real one's):

```
tools\probe\.venv\Scripts\python.exe tools\sim\run.py
```

## Starting library

The firmware has a starting library built in, used only when the controller has no library yet.
Without your own, the build uses `library/example/`: three example songs and a setlist, no sounds
(add them on the controller or the web page).

To start from your own: `tools/import_gig.py` makes `library/controller.json` from a Gig Performer
file, then `tools/make_starter.py` adds pedal presets from a `probe.py backup` and writes
`library/starter.json` and `starter.bin`, which the build then uses instead. `make_starter.py` names
the author's own presets and songs: change those lines for yours. `library/` is kept out of git apart
from the example.

The simulator test (`tools/sim`) checks counts and names from the author's own starting library, so
those checks fail with the example one.

## Layout

- `components/openrig_link`: messages (`orl_codec.c`, plain C), USB link, pedal session. Every send
  goes through `orl_allowed`, which refuses anything that writes the pedal's flash, except
  the output limiter's two settings (`orl_limiter`), which an installed OpenRig saves. The latency choice (`orl_mode_set`) only
  goes out in the form that doesn't save it.
- `components/board`: screen, touch, footswitches.
- `components/rig`: songs, tones, tempo and the slot planner (plain C).
- `main`: the app. `stage.c` plays songs and loads slots, `store.c` keeps the library, `ui.c` draws,
  `ui_ctl.c` the bars that set an effect (which ones: `rig_ctl.c`), `ui_exp.c` the expression pedals' square, `ui_jam_chain.c` Jam mode's signal chain, `ui_pages.c` the other pages and the tuner, `foot.c` learns the footswitch order,
  `net.c` runs the WiFi and `web.c` the page's API. The page itself is `../web/index.html`.
