# Printed enclosure

A 280 x 148.5 x 47 mm box for the controller, the ToneX One and a built-in stereo DI, plus a 112.5 mm tray on its left end
that holds a Behringer MA400 in-ear mixer. It prints in sections
that fit a 180 x 180 mm bed. **This is a first version: nothing has been printed or test-fitted yet.**

Measure the real parts first. The sizes at the top of `rig-enclosure.scad` come partly from shop listings:
footswitch thread and depth (24 mm under the panel, measured), ToneX One (38 x 94 x 33 body, width measured), input jack, 9 V socket, XLR sockets, transformers. Change them there
in [OpenSCAD](https://openscad.org) (free) and export again if they differ.

| File in `stl/` | Print | How |
|---|---|---|
| `shell_left`, `shell_right` | 1 each | as they lie: top face on the bed |
| `base_left`, `base_right` | 1 each | flat |
| `screen_bar` | 2 | flat, pegs up |
| `usb_door` | 1 | flat |
| `ma400_tray` | 1 | flat, flange up |

Suggested: PETG, 0.2 mm layers, 4 walls, 40 % infill. The large round holes in the back may need supports.
Use plastic, not metal-filled filament: the controller's WiFi has to get out.

**Hardware:** 17 M3 heat-set inserts (4.0 mm holes), 13 M3 x 10 countersunk screws for the base and the tray, 4 M3 x 8 for the screen
bars, 7 M3 x 16 with nuts for the joint, 4 screws for the XLR sockets, stick-on rubber feet, 3M Dual Lock
(or Velcro) for the MA400, and a rubber grommet for the 12 mm hole in the left wall (Essentra 498094).

**Order**
1. Print `template.pdf` at 100 % (check the 100 mm line) and try the positions in cardboard.
2. Press the inserts into the posts. Bolt the two shell halves together before anything else goes in; a little glue helps.
3. Put the screen in from below, the right way up (terminals towards the front), and hold it with the two bars. Don't force
   them: use thin foam if the board is loose, and file the pads if it is tight.
4. Fit the switches and sockets. The ToneX stands between its four corners on the base, with its USB end at the front opening.
5. Close the base. Its two halves meet away from the shell's joint, so the screws tie everything together.
6. Screw the tray to the left end (the two inserts in the left wall), then stick the MA400 on it, label facing the player.
   The monitor cable (stereo, from the ToneX output, wired alongside the DI transformers) comes out of the grommet
   and plugs into the MA400's Monitor Input with a flat right-angle TRS plug.

Wiring for the DI, ground lift and the MA400 feed: open `wiring.html` in a browser.

The expression pedals aren't fixed to the box yet: only a hole for their wires, on the right side.
