# Printed enclosure

## Slim, 10 switches (`rig-slim.scad`, `stl-slim/`)

250 x 181.4 mm, 45 mm high at the back and 27 at the front (5 mm more with rubber feet), 11° slope. Ten footswitches: eight
on the slope, 72 mm apart across and 66 front to back, plus two seldom used ones in front of the ToneX. The layout was built
and played as a cardboard prototype. **The printed version is checked on the computer only: nothing has been printed yet.**

![From above](slim-look.png)

- **Everything electric hangs from the top.** The base is only a cover: take out its screws and it comes off with no wires on it.
- **Expression pedals:** one 3.5 mm TRRS jack (Tensility 54-00082) in the right wall, sunk 1.5 mm, 62 mm from the front,
  halfway up the wall. Its right-angle plug points to the front, and the cable makes one easy bend into pedal 1.
- **ToneX One:** right at the back edge. Take the nut and washer off its guitar jack; the jack slides up a slot in the back
  wall from below, and the nut goes back on outside. A tongue on the base fills the slot. USB is behind a door on the right.
- **Screen:** drops in from above, flush, stuck to a ledge with thin double-sided tape. Push it out from below.
- **In-ear mixer (Behringer MA400):** stays Velcroed to its own plate, which bolts to the left wall with two thumb screws.
  The in-ear cable's right-angle 1/4" plug comes straight out of a slot in the left wall into the MA400's monitor input. It slides
  in and out, and 2 mm up and further down, to line up.
- **Pedal plate:** two Sonicake Vexpress pedals on a plate that bolts to the box with two thumb screws, 30 mm from the box and
  40 mm apart, front edge 10 mm behind the box's. The pedals' own bottom screws hold them to it. The whole rig then lifts as one piece, about 56 cm wide with the MA400. Each side comes off
  with two thumb screws and its cable.

![As one unit](slim-unit.png)

![Measurements from above](slim-measures.png)

![The MA400's side](slim-ma400.png)

![Inside](slim-inside.png)

![Mounts](slim-mounts.png)

### Print

Fits a bed of 220 x 220 mm. Every part is already turned the way it prints; the four top pieces lie with their visible face down.
PETG (not metal-filled: the WiFi has to get out), 0.2 mm layers, 4 walls, 40 % infill; 100 % for the two pedal plate halves and the splice.

| File in `stl-slim/` | Size (mm) | Print | Supports |
|---|---|---|---|
| `test_left`, `test_right`, `test_pedal` | 94 x 42, 70 x 50, 62 x 139 | optional, 1 each | no |
| `deck_left` | 136 x 88 | 1 | only under the ledge in the screen recess, 2.5 mm high |
| `deck_right` | 114 x 88 | 1 | no; a 32 mm bridge over the USB door |
| `slope_left`, `slope_right` | 136 x 99, 114 x 99 | 1 each | no |
| `base_left`, `base_right` | 120 x 181, 130 x 181 | 1 each | no |
| `usb_door`, `trafo_strap` | small | 1 each | no |
| `ma400_plate` | 154 x 173 | 1 | no |
| `pedal_plate_a`, `pedal_plate_b` | 159 x 177, 84 x 156 | 1 each | no |
| `pedal_splice` | 38 x 154 | 1 | no |

The first two test prints are cut out of the real parts. The sizes in the model are measured by now, so they only show how accurate
the printer is: try the boards, the transformers and the pedal jack in them. `test_pedal` is a thin card: hold it against the bottom of a pedal, its four holes should show the four corner screws. If something is off, change its size at the top of `rig-slim.scad` in [OpenSCAD](https://openscad.org) (free).

### Hardware

| What | Screws |
|---|---|
| Base | 13 M3 x 8 countersunk |
| MA400 plate and pedal plate to the box | 4 M4 x 16 thumb screws, knobs up to 16 mm |
| Pedal plate's two halves | 8 M3 x 10 countersunk, from above through the splice |
| Pedals to their plate | 8 self-tapping screws for plastic, M3 x 8, pan head, flat end (the pedals' own are the same but 6 mm, too short), each with an M3 washer, 7 mm across |
| Joints of the top | 12 M3 x 10 cap screws, 12 M3 nuts |
| Transformer strap | 1 M3 x 8 |
| Footswitch board (SparkFun SX1509) | 4 M3 x 8, straight into the plastic |
| Expression pedal board (ADS1115, blue "V280") | 2 M2 x 6, straight into the plastic |
| XLR sockets | 4 M3 with nuts |

Also: 22 M3 heat-set inserts (4.0 mm holes: 13 base, 1 strap, 8 pedal plate), 4 M4 heat-set inserts, 6 mm long (5.6 mm holes,
left and right walls), Velcro for the MA400, 2 mm stick-on rubber for under both plates, 6 stick-on rubber feet 5 mm high and up to 16 mm wide, thin
double-sided tape for the screen, a little foam for the ToneX's top and under the transformer strap, small cable ties.

### Order

1. Press in the inserts. Push the nuts into their six-sided pockets.
2. Bolt the two deck pieces together, then the two slope pieces, then deck to slope, **before** anything else goes in. A thin line
   of glue on the joint faces makes it one solid part. The deck to slope joint has no screw under the screen, so glue helps there.
3. Switches, lower nut turned all the way down to the body so they hang as high as possible, with the lugs pointing to the right, except the two at the right edge and the extra one at the right: lugs to the left.
4. Sockets in the back wall, from the left: 9 V, XLR L, XLR R, ground lift. Pedal jack in the right wall.
5. Transformers in the pockets marked L and R, a bit of foam on each, strap on top. The leads come out of the open sides.
6. Footswitch board on its four posts; there is 10 mm behind it for a socket strip and 14 mm in front of it for jumper plugs.
   Pedal board: screws at its two holes, pins toward the back of the box.
7. Screen from above, green terminals toward the player.
8. ToneX up from below with a strip of foam on its top, then washer and nut outside.
9. Tie the ToneX output cable and the in-ear cable to the anchors beside the transformers, then lay the in-ear plug's barrel
   in the slot in the left wall, with about 6 cm of loose cable inside, and close the base.
10. MA400 plate: pull the in-ear plug out of the box a little and plug it into the MA400. Lift the box's left side, slide the plate
    under it so the plug's barrel goes back into its slot, set the two left-hand feet in the plate's holes, tighten the two thumb screws.
11. Pedals: drill the holes for the wire 25 mm from the front (heel) end and 17 mm above the underside, on both sides of pedal 1 and
    on the left side of pedal 2. Peel off the rubber feet. The four corner screws, now 8 mm long, go in from under the plate.
    Then stick 2 mm rubber on the underside **right under each pedal**, so your weight goes straight down to the floor: one strip
    50 x 20 mm just behind the front pair of screws, one 50 x 15 mm just in front of the back pair, and one along the plate's front
    edge. None on the part that goes under the box.
12. Pedal plate: butt the two halves together and screw the splice over the joint. Slide the plate under the box so the two
    right-hand feet sit in its holes, tighten the two thumb screws, then plug in the pedal cable. Its plug points to the front and
    the cable passes over the front thumb screw into pedal 1.

### Wiring

For the DI, the ground lift and the in-ear feed, open `wiring.html` in a browser. It was drawn for an earlier box: the separate guitar
input jack and the grommet in it are gone, and the expression pedals aren't in it yet.
