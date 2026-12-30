# ToneX Rig

A song-based stage controller for the **ToneX One** pedal running **[OpenRig](https://github.com/askitcommv-bit/openrig-tonex-one)** firmware,
built on a **Waveshare ESP32-S3 4.3" touchscreen** with footswitches. It replaces a laptop running
Gig Performer for a cover band: pick a song and the footswitches play that song's parts, with
tempo-synced delays, effect switches and tap tempo. Songs, setlists and sounds are edited
from a web page on your phone or desktop.

It never writes your presets or firmware in the pedal's flash. Songs are loaded into the pedal's RAM presets as
you go, and switching the pedal off and on brings its own presets back. (One setting can be saved in the pedal: its
output limiter, and only if you change it here.)

![The prototype: a pedalboard with six labelled footswitches and two more, the Waveshare touchscreen in the middle, and the ToneX One on the right](docs/images/hardware-prototype.jpg)

*The first prototype: the Waveshare touchscreen and eight footswitches next to the ToneX One. The screen
shows an early build that listed the pedal's presets; the stage screen it has now is shown below.*

## Screenshots

The songs and sounds shown are examples.

**The controller's touchscreen**

<table>
  <tr>
    <td><img src="docs/images/screen-stage.png" alt="Stage screen: the song, its tempo, tap tempo and effect switches on top, the song's parts below" width="400"></td>
    <td><img src="docs/images/screen-adjust-part.png" alt="Holding a part's button lists the blocks of its sound" width="400"></td>
  </tr>
  <tr>
    <td align="center">On stage: the song's parts and effect switches, the next song</td>
    <td align="center">Hold a part to adjust its sound</td>
  </tr>
  <tr>
    <td><img src="docs/images/screen-adjust-effect.png" alt="Sliders for a delay whose time follows the song's tempo" width="400"></td>
    <td><img src="docs/images/screen-volume-eq.png" alt="Master volume and EQ sliders" width="400"></td>
  </tr>
  <tr>
    <td align="center">Adjust an effect, heard live (tall bars from 3.42)</td>
    <td align="center">Master volume and EQ</td>
  </tr>
  <tr>
    <td><img src="docs/images/screen-tuner.png" alt="Tuner showing E3, 12 cents flat" width="400"></td>
    <td><img src="docs/images/screen-wifi.png" alt="QR codes to join the controller's WiFi and open the web page" width="400"></td>
  </tr>
  <tr>
    <td align="center">Tuner (hold NEXT)</td>
    <td align="center">Scan to join its WiFi and open the web page</td>
  </tr>
</table>

**The web page**

![Sound editor in the desktop layout: the signal chain as tiles with level meters, two amp paths, and the delay's settings](docs/images/web-sound-editor.png)

<table>
  <tr>
    <td><img src="docs/images/web-phone-songs.png" alt="Song list on a phone" width="260"></td>
    <td><img src="docs/images/web-phone-song.png" alt="Editing a song on a phone: tempo, parts and their sounds, footswitches" width="260"></td>
    <td><img src="docs/images/web-phone-setlist.png" alt="A setlist on a phone, with a break" width="260"></td>
  </tr>
  <tr>
    <td align="center">Songs</td>
    <td align="center">A song: tempo, parts, sounds, footswitches</td>
    <td align="center">A setlist, with a break</td>
  </tr>
</table>

## Features

**On stage**
- Songs with up to 6 parts each (verse, chorus, solo...), a tempo, and 6 footswitches per song: part
  change, effect on/off, effect while held, tap tempo.
- Setlists with break screens that show the next song.
- The current, next and previous songs are preloaded into the pedal's 16 slots, so changes are instant.
- Delays follow the song's tempo, each with its own note value. Tap tempo can be on a switch.
- Tremolos that stay with the band, with pedal firmware that has the beat clock (1.4.7 and later): they run at
  exactly the song's tempo, and a **Beat 1** button starts them on the press,
  or a little later: 50 ms unless you change it (tap Edit, then the Beat 1 button, or the song's page in the browser; 0 to 150 ms, for all songs). More
  presses on the quarter notes are averaged.
- A part can cut the delay and reverb tails of what played before, for a heavy sound that would otherwise stutter
  while the pedal plays both.
- Hold a button on the touchscreen to adjust that part or effect, with every control it has. Keep the change for
  this part, the whole song, or everywhere the sound is used.
- **Jam mode**, for playing without songs: each of ten footswitches (two extra ones are optional) turns a favorite effect
  on or off, or steps through your amp presets, pairs of amps with their EQs. The screen shows what every switch and
  pedal does, as tiles or as the signal chain with the switch numbers on the effects. A press that would overload the pedal is refused instead of making it stutter.
  **Save** keeps what you came up with as a sound for your songs. Up to 20 boards, made on the
  touchscreen or the web page.
- Master volume (the pedal's own knob) and a master EQ on every sound: OpenRig's 5-band parametric with
  its own low and high cut, edited on a curve like the sound editor's EQ (gains on the touchscreen too), with
  an on/off switch to compare that keeps the settings.
- Input level: turn the guitar up or down before every sound, with a meter that also shows when the guitar itself
  overloads the pedal.
- Latency: with pedal firmware that has both (a test build for now), choose Low Latency for simple sounds or High Headroom
  for more effects at once. The controller sets it again each time the pedal connects.
- Tuner (hold NEXT), which is also the standby: the pedal is muted and hardly works, and the screen goes dark after
  5 minutes without a string. Any footswitch or a touch brings back the screen and your sound.
- Up to two expression pedals (optional, on an ADS1115 board): each sound says what they move: its volume, a CryBaby
  Wah, and any slider of any effect or amp, several with one sweep, each with its own heel and toe settings. The volume comes after the amps, so delays and reverbs ring on. A test page shows what the pedals send.

**Web page** (the controller's own WiFi, or your home network at `http://tonex.local`)
- Edit songs, parts, footswitches and setlists.
- Sound editor: effects and their settings, amps and cabs, drag to reorder the chain, one or two
  paths with pan and blend. You hear every change live. On a wide screen it uses a desktop layout like
  the OpenRig app's, with level meters on each block and a gain reduction meter on compressors.
- Songs beside the sounds on a wide screen: click a song to play it and see its parts, click a part to play it
  and edit its sound. Right-click for new parts, footswitches, tempo and more.
- Dynamic EQ: four bands that act only while their range is loud, on a curve that shows live what they do.
- Stereo effects of pedal firmware 1.4.18: two wideners, the Stereo Expander and the Attack Doubler.
- Level matching on a wide screen: audition either amp alone, compare left and right (peaks and loudness)
  with a one-click fix for the louder amp, and match every sound to a loudness target in LUFS.
- Save an effect with its settings as a favorite, or a pair of amps as a preset, and load them into any sound.
- Save a sound with the BPM you usually play it at, and hear it at that tempo while you edit it. In a song
  the song's tempo counts.
- Sort sounds by dragging them, delete them, and leave song parts without a sound until you get to them: the
  song list shows which songs still need one.
- Add files: NAM amp captures (`.nam`, A2), cab impulse responses (`.wav`) and OpenRig exports
  (`.txpreset`, `.txsetlist`, `.txbackup`). They are converted in the browser.
- Back up and restore the whole library in one file.
- Install firmware updates over WiFi. If a new version doesn't start properly, the old one comes back
  by itself.
- Try OpenRig pedal firmware you built yourself: upload it (`tools/pedal_bundle.py` packs a build) and
  the controller starts it in the pedal's RAM, optionally every time the rig is switched on. Nothing is
  installed: switching the pedal off, or "Back to installed firmware", brings back the one in its flash.

**Safety**
- Every message to the pedal passes a gate that refuses anything that would write its presets or firmware. The one
  setting it lets through that a pedal with OpenRig installed saves in its flash is the output limiter.
  The only restarts it lets through are into the boot ROM loader (which can only write RAM) and into the
  installed firmware.
- A slot that may be playing is never written. Loading runs in small slices, so a footswitch press
  never waits.

## Hardware

| Part | Notes |
|---|---|
| [Waveshare ESP32-S3-Touch-LCD-4.3B](https://www.waveshare.com/esp32-s3-touch-lcd-4.3b.htm) | 800x480 touchscreen, 16 MB flash, 8 MB PSRAM |
| SX1509 footswitch board, 8 switches | PREV / NEXT plus 6 song switches. The order is learned on the controller |
| IK Multimedia ToneX One | Running OpenRig: pedal firmware 1.3.60 (OpenRig v1.4.96), 1.3.68 (v1.5.11), 1.3.73 (v1.5.15), 1.3.75 (v1.5.16), 1.3.81 (v1.5.20-rc.1), 1.3.83 (v1.5.20), 1.4.1 (v1.6.0-rc.2), 1.4.2 (v1.6.0-rc.4), 1.4.4 (v1.6.0-rc.6), 1.4.5 (v1.6.0-rc.8), 1.4.7 (v1.6.0-rc.10), 1.4.8 (v1.6.0-rc.11), 1.4.9 (v1.6.0-rc.12), 1.4.11 (v1.6.0-rc.14), 1.4.12 (v1.6.0-rc.15), 1.4.14 (v1.6.0 and its rc.17), 1.4.16 (v1.6.2), 1.4.17 (v1.6.3-rc.1), 1.4.18 (-rc.3), 1.4.19 (-rc.4) or 1.4.20 (-rc.5). 1.4.9 is installed on a real pedal, 1.3.81, 1.4.1, 1.4.2, 1.4.4, 1.4.5, 1.4.12 and 1.4.14 have run on one from RAM only, and 1.3.75, 1.3.83, 1.4.7, 1.4.8, 1.4.11 1.4.16 to 1.4.18 haven't been tried on one. 1.4.19 has, from RAM: it whines on high-CPU sounds. So has our build of 1.4.20 with both latency modes: clean in High Headroom, and it whines on those sounds in Low Latency. 1.4.14 stutters on high-CPU sounds on the ToneX One: use 1.4.12 until 1.4.16, which should fix that, has been tried |

The board has a single USB-C port. It connects to the pedal on stage and to a PC for the first
install. Power it from 9 V at the screw terminals.

## Install

Download the latest firmware from [Releases](../../releases):

- **`tonex_rig-<version>-full.bin`**: the first install, over USB. Hold **BOOT** while plugging the
  board into the PC, then:
  ```
  python -m esptool --chip esp32s3 -p COMx write-flash 0 tonex_rig-<version>-full.bin
  ```
  Back up what is on the board first (see [firmware/README.md](firmware/README.md)).
- **`tonex_rig-<version>.bin`**: updates. On the web page choose **More > Choose an update**, or use
  **Menu > Update from a PC** on the controller to put it in download mode without reaching BOOT.

A new controller starts with three example songs and no sounds. Copy the pedal's presets in from
**Menu > Sounds**, or build sounds on the web page.

## Build from source

ESP-IDF 6.0.2. See [firmware/README.md](firmware/README.md) for building, flashing, tests and the code layout.

| Folder | What's there |
|---|---|
| [`firmware/`](firmware) | The controller (ESP-IDF, C): pedal link, song and slot logic, screen, WiFi, web API |
| [`web/`](web) | The web page, built into the firmware. `web/dev.py` serves it against a fake controller |
| [`tools/probe/`](tools/probe) | PC-side Python tools for testing against the real pedal over USB |
| [`tools/pedal_bundle.py`](tools/pedal_bundle.py) | Packs an OpenRig firmware build into a `.orb` file the controller can start on the pedal |
| [`tools/export_openrig.py`](tools/export_openrig.py) | Song parts or sounds of a controller backup as OpenRig preset files (`.txpreset`, captures included), as the pedal plays them |
| [`tools/sim/`](tools/sim), [`tools/tests/`](tools/tests) | The firmware's logic against a simulated pedal, on the PC |
| [`library/example/`](library/example) | The starting library a public build gets |
| [`docs/pedal-findings.md`](docs/pedal-findings.md) | Measurements and rules about how the pedal behaves |

## Credits

Pin assignments and panel set-up for the Waveshare board come from
[TonexOneController](https://github.com/Builty/TonexOneController) by Greg Smith (Apache 2.0). The pedal
protocol follows [OpenRig](https://github.com/askitcommv-bit/openrig-tonex-one)'s documentation and source (MIT). See [NOTICE](NOTICE).

Not affiliated with IK Multimedia, Waveshare or the OpenRig project. ToneX is a trademark of IK Multimedia.

## License

MIT, see [LICENSE](LICENSE). Parts taken from other projects keep their own licenses, listed in [NOTICE](NOTICE).
