# Printed enclosure

Two designs. The **sloped** one is the one being worked on; the flat one below it is the first version.

## Sloped (`rig-sloped.scad`, `stl-sloped/`)

280 x 191 mm, 52 mm high at the back and 32 at the front. The screen and the ToneX sit on a flat back deck; the
eight footswitches are on an 11° slope in front, 72 mm apart along it. Same layout as the cardboard prototype
(`template-sloped.pdf`). **First version: nothing printed or test-fitted yet, and the expression pedal and MA400
trays aren't drawn for it yet.**

![The pieces](sloped-exploded.png)

The top prints in four pieces, each with its visible face down on the printer's bed so it comes out smooth.
They bolt together through flanges inside, so no screws show from outside. A small V-groove (2 wide, 1 deep)
runs along the left/right joint, over the deck, down the slope and down the back and front walls, so the joint reads
as a design line. The deck/slope joint sits on the bend, where there's already an edge.

| File in `stl-sloped/` | Size (mm) | Print | How |
|---|---|---|---|
| `deck_left`, `deck_right` | 156 x 90, 124 x 90 | 1 each | as they lie: deck face on the bed |
| `slope_left`, `slope_right` | 156 x 108, 124 x 108 | 1 each | as they lie: slope face on the bed |
| `base_left`, `base_right` | 120 x 191, 160 x 191 | 1 each | flat; needs a bed at least 195 mm in one direction |
| `screen_bar` | 87 long | 2 | flat, pegs up |
| `usb_door` | 44 x 36 | 1 | flat |

Suggested: PETG, 0.2 mm layers, 4 walls, 40 % infill, no supports. A textured bed gives the top a matte finish.
Plastic, not metal-filled filament: the controller's WiFi has to get out.

**Hardware:** 21 M3 heat-set inserts (4.0 mm holes), 15 M3 x 10 countersunk screws for the base, 11 M3 x 10 cap screws
and 11 M3 nuts for the joints, 4 M3 x 8 for the screen bars, 4 screws for the XLR sockets (one diagonal each), thin
foam strip for the ToneX, stick-on rubber feet.

**Order**
1. Press the inserts into the posts and blocks.
2. Push each nut into its six-sided pocket. Bolt the two **deck** pieces together, then the two **slope** pieces, then deck
   to slope (5 screws along the bend). Heads go on the left or deck side, nuts on the other. A thin line of glue
   (superglue or 5-minute epoxy) on the joint faces first makes it one solid part; leave it out to take it apart later.
3. Screen: glass first, from below, into its rim under the deck, with the screw terminals towards the player
   (`screen_turned` in the file if they face the back). Hold it with the two bars: pegs into the board's corner holes, a
   screw at each end.
4. Switches into the slope; sockets into the back wall: 9 V, ground lift, XLR L, XLR R, guitar input (from the left).
5. ToneX: on its four corner blocks on the base, knob end towards the screen, USB end at the right wall's door. A strip
   of foam on its top takes up the 1 mm under the deck.
6. Close the base. Its joint is at a different place from the top's, so it ties the pieces together.

**Changed from the cardboard:** the glass sits under the deck in a rim (protected, held by the bars) instead of on top;
the opening shows the picture only. The guitar input moved to 140 mm from the left (was 156) to clear the joint.

## Flat (`rig-enclosure.scad`, `stl/`)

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
