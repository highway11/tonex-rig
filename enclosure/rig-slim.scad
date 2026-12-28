// ToneX rig enclosure, slim version: 10 footswitches, screen dropped in from above, the ToneX right at the back edge
// with its own guitar jack through the wall, and a 3.5 mm TRRS jack for the expression pedals.
//
// The top prints in 4 pieces (deck and slope, each left and right), every one with its visible face down on the bed.
// Everything electric hangs from the top, so the base is only a cover and comes off with no wires on it.
//
// x = from the left side, yb = from the BACK edge, z = up from the underside of the base. All sizes in mm.
// Render one part:  openscad -D part="\"deck_left\"" -o deck_left.stl rig-slim.scad

part = "assembly";   // deck_left, deck_right, slope_left, slope_right, base_left, base_right, usb_door, trafo_strap,
                     // ma400_plate, pedal_plate_a, pedal_plate_b,
                     // pedal_splice, test_left, test_right, test_pedal, assembly, exploded, inside, parts, shell, base

/* [Parts, measured unless noted] */
switch_hole   = 12.5;            // footswitch thread 12 mm
switch_depth  = 20;              // below the panel, wires included
switch_body   = [13, 25, 8];     // room for it, from the hole: to the end without lugs (the switch itself 10.4), to past the lugs
                                 // (19.5, the rest is for the wires), half its width (6.5)
tonex         = [94, 38, 33];    // body: length, width, height
tonex_win     = [92, 35];        // opening over it, a little smaller than the body
tonex_jack    = [57, 14];        // its guitar jack: from the knob end, above its underside
tonex_out     = 35;              // knob end to the output jack
tonex_hole    = 10.2;            // for the guitar jack's 9.4 mm thread
glass         = [112.4, 75.1];   // screen
glass_pocket  = 2.5;             // glass just under 2, plus its tape
board         = [107.6, 69.6];   // hole under the glass, for the screen's circuit board
dc_hole       = 8.2;             // 9 V socket: Switchcraft 721A
lift_hole     = 6.4;             // ground lift toggle
xlr_hole      = 24;  xlr_screws = [19, 24];   // Neutrik D size
mon_plug = [13, 17];             // in-ear cable's right-angle 1/4" plug, plugged in: barrel, and from the MA400's face to the
                                 // middle of the barrel (its jack stands out about 3 of that)
mon_play = 2;                    // the barrel can sit this much higher in its slot (and lower, down to the base)
trrs_hole     = 9.6;             // expression pedals: Tensility 54-00082, wall 1.0-4.8, 11 mm flange, nut inside
insert_hole   = 4.0;             // M3 heat-set insert

/* [Boards under the slope: middle x, middle yb] */
sx_pos   = [102, 130];  sx_board  = [35.56, 25.4];  sx_holes = [30.734, 20.574];   // SX1509 (SparkFun's board file)
sx_lift  = 10;                   // room behind it for a socket strip and wires
ads_pos  = [200, 126];  ads_board = [28.5, 18];  ads_holes = 22.3;  ads_edge = 2.7;  // ADS1115 "V280" (measured)
ads_lift = 5;
trafo    = [15, 15, 12];  trafo_x = [41, 67];  trafo_yb = 134;                     // 2 x Neutrik NTE10/3 (14 x 15 x 12)
m3_self  = 2.8;  m2_self = 1.7;  // M3 and M2 screws straight into the plastic
ties     = [[20, 130], [79, 148], [170, 148]];                                     // cable tie anchors: x, yb

/* [Box] */
pitch = 72;  edge = 17;  rows = 66;  a = 11;  s0 = 14;  sf = 15;
Hb = 45;  g0 = 6;  wall = 3;  lid = 4;  base = 3;  r = 6;
seam = 135.5;  groove = 1;  fl = 5;  fd = 12;  base_seam = 120;

W   = 2*edge + 3*pitch;
sx  = [for (i=[0:3]) edge + i*pitch];
kb  = g0 + glass[1] + 7;                       // the bend, from the back edge
L   = s0 + rows + sf;                          // slope length
D   = kb + L*cos(a);
Hf  = Hb - L*sin(a);
zl  = Hb - lid;                                // underside of the deck
scx = 61.7;                                    // screen centre x
tx0 = 141;  tyc = 20.5;                        // ToneX lying sideways: knob end x, centre yb
skin = 1.5;                                    // back wall left behind the ToneX
tl  = zl - base - tonex[2] - 1;                // what the ToneX stands on; the 1 is for a strip of foam on its top
jx  = tx0 + tonex_jack[0];  jz = base + tl + tonex_jack[1];
new_sw = [[158, 54, 1], [230, 54, -1]];        // the two extra switches: x, yb, which way the lugs point
lug = [1, 1, 1, -1];                           // the same for the four columns
xlr = [[33, 18.5], [60, 18.5]];
dc = [13, 11.5];  lift = [82, 16];
usb = [12.5, 44, 8, 40];                       // ToneX USB door in the right wall: yb from, to, z from, to
trrs = [D-62, (Hb-(D-62-kb)*tan(a))/2];        // pedal jack in the right wall: 62 from the front, halfway up the wall there. Its
                                               // right-angle plug points to the front, so the cable needs one easy bend into pedal 1
posts = [[243,7], [243,68], [194,76], [122,76],                                  // deck: x, yb, all with a screw
         [7,150], [58,173], [119,173], [197,173], [243,133],
         [58,98], [7,118]];     // slope
stubs = [[104,7,0], [7,32.5,1]];             // short ones under the screen, held by the back (0) or left (1) wall
screws = concat(posts, [for (s=stubs) [s[0], s[1]]]);
feet  = [[16,20], [230,20], [16,164], [230,164], [88,160], [165,160]];             // stick-on, 5 mm high

/* [MA400 on its own plate, bolted to the box's left wall like the pedals] */
foot = 5;                                      // the box's rubber feet; both plates are 3 mm and reach under the box
ma = [104, 58, 33];  ma_back = D - 50 - ma[1]; // its front face is 50 mm behind the front edge, room for the phones plug
ma_knobs = [[32.5, 20, 8], [151, 20, 9]];        // M4 thumb screws: yb, z, depth of the hole. Behind and in front of the MA400
ma_in = [11, 16];                              // its monitor input: from the edge beside the box, above its underside
mon_yb = ma_back - mon_plug[1];  // the plug's barrel comes straight out of the box here
mon_z  = ma_in[1] + .5;                        // the Velcro lifts the MA400 a little
mon_w  = mon_plug[0] + 1;                      // width of the slot

/* [Expression pedals: 2 x Sonicake Vexpress on a plate that bolts to the box, so it all lifts as one] */
ped = [62, 139, 61];  ped_gap = [30, 40];  // box to pedal 1, pedal 1 to pedal 2
ped_yb = D - 10 - ped[1];                      // back edge of the pedals; their front edge is 10 mm behind the box's
ped_hole = 25;                                 // the wire's hole, from the pedal's front end: in line with the box's jack
ped_screws = [[19,131], [21.5,8]];             // the pedal's bottom screws: from its middle, from its front end (measured)
ped_bump = [0, 92.5, 30, 25];                  // the raised square on its underside, 3 high: middle, middle from the front end, size
knobs = [[68, 20], [146, 9]];                  // M4 thumb screws into the box's right wall: yb, z. The front one is low, the pedal
                                               // cable passes over it
ped_wire = [D-10-ped_hole, 17];                // the wire's hole in the pedals: yb, z
m4_insert = 5.6;                               // M4 heat-set insert
p1 = W + ped_gap[0];  p2 = p1 + ped[0] + ped_gap[1];  pend = p2 + ped[0];
pj = p1 + ped[0] + ped_gap[1]/2;               // where the plate's two halves meet
deck1 = 5;  deck2 = 3;  splice = 5;            // tops of the raised parts between box, pedal 1 and pedal 2

function sy(s) = kb + s*cos(a);
function sz(s) = Hb - s*sin(a);
function ss(yb) = (yb - kb)/cos(a);            // yb to the distance along the slope
function under(yb, t) = Hb - (yb > kb ? (yb-kb)*tan(a) : 0) - t/(yb > kb ? cos(a) : 1);   // t below the top
lr_bolts   = [[9, 15], [22, zl-fd/2], [70, zl-fd/2], [120, under(120, lid+fd/2)], [165, under(165, lid+fd/2)], [D-9, 15]];
bend_bolts = [[8, 15], [18, zl-fd/2], [103, zl-fd/2], [148, zl-fd/2], [208, zl-fd/2], [W-8, 15]];
$fn = 48;  e = 0.01;

module at(x, yb, z=0) translate([x, D-yb, z]) children();
module box(x0, x1, yb0, yb1, z0, z1) translate([x0, D-yb1, z0]) cube([x1-x0, yb1-yb0, z1-z0]);
module on_slope(x, s, dz=0) at(x, sy(s), sz(s)) rotate([a,0,0]) translate([0,0,dz]) children();
module hang(p, h=0) on_slope(p[0], ss(p[1]), -lid-h) children();                   // under the slope; y points to the back
module prism(x0=0, len=W) translate([x0,0,0]) rotate([90,0,90]) linear_extrude(len) children();
module prof() polygon([[0,0], [D,0], [D,Hb], [D-kb,Hb], [0,Hf]]);
module core2d(t, w) polygon([[w,-1], [D-w,-1], [D-w,Hb-t],
  [(Hb - t - Hf + t/cos(a))/tan(a), Hb-t], [w, Hf + w*tan(a) - t/cos(a)]]);
module plan(w=0) { rr = max(r-w, .5); offset(r=rr) offset(delta=-w-rr) square([W, D]); }
module outer() intersection() { prism() prof(); translate([0,0,base]) linear_extrude(Hb) plan(); }
module core(t, w) intersection() { prism(-1, W+2) core2d(t, w); translate([0,0,-2]) linear_extrude(Hb+4) plan(w); }
module back_hole(x, z, d) at(x, -1, z) rotate([90,0,0]) linear_extrude(wall+2)
  if (d > 12) intersection() {                 // big holes get a flat top, so they print without supports
    hull() { circle(d=d); translate([0, -d/sqrt(2)]) square(.1, center=true); }
    translate([-d, -14.5]) square([2*d, 2*d]);
  } else circle(d=d);
module sw_body(dir) {                          // footswitch below the panel, lugs to the right (1) or the left (-1)
  translate([0,0,-switch_depth]) translate([dir>0 ? -switch_body[0] : -switch_body[1], -switch_body[2], 0])
    cube([switch_body[0]+switch_body[1], 2*switch_body[2], switch_depth-.1]);
}
module all_switches() {
  for (i=[0:3], s=[s0, s0+rows]) on_slope(sx[i], s, -lid) sw_body(lug[i]);
  for (n=new_sw) at(n[0], n[1], zl) sw_body(n[2]);
}

module keepout() {                             // room the parts need, kept clear of posts and flanges
  minkowski() { all_switches(); cube([1,1,.02], center=true); }
  for (x=sx, s=[s0, s0+rows]) on_slope(x, s, -lid-5) cylinder(d=21, h=5);
  for (n=new_sw) at(n[0], n[1], zl-5) cylinder(d=21, h=5);
  box(tx0-.4, tx0+tonex[0]+.4, tyc-tonex[1]/2-1, tyc+tonex[1]/2+.6, base-1, zl);   // ToneX goes straight up from below
  box(24, 98, 78, 94.5, base-1, 35);           // wires out of the screen's green terminals
  box(124, 142, 32, 58, base-1, 37.5);         // the USB plug on the screen's board
}

module shell_solid() {
  difference() { outer(); core(lid, wall); }
  intersection() {
    outer();
    difference() {
      union() {
        for (p=posts) at(p[0], p[1], base) cylinder(d=9, h=Hb);
        box(W-wall-9, W-wall+e, knobs[0][0]-7, knobs[0][0]+7, 13, Hb);               // for the pedal plate's thumb screws
        box(W-wall-9, W-wall+e, knobs[1][0]-6.5, knobs[1][0]+7, base, Hb);
        box(wall-e, wall+9, ma_knobs[1][0]-6.5, ma_knobs[1][0]+7, 13, Hb);          // and for the MA400's
        intersection() {                       // joint flanges, inside the walls and the top
          difference() { core(lid-e, wall-e); core(lid+fd, wall+fd); }
          union() { translate([seam-fl, -1, -1]) cube([2*fl, D+2, Hb+2]); box(-1, W+1, kb-fl, kb+fl, -1, Hb+1); }
        }
      }
      keepout();
    }
  }
  for (s=stubs) hull() {                       // 45 degrees underneath, so they print without supports
    at(s[0], s[1], base) cylinder(d=9, h=13);
    if (s[2]) box(wall-1, wall, s[1]-4.5, s[1]+4.5, base, 26); else box(s[0]-4.5, s[0]+4.5, wall-1, wall, base, 26);
  }
  hull() { box(wall-e, 12, ma_knobs[0][0]-6.5, ma_knobs[0][0]+6.5, 13, 27); box(wall-e, wall+.5, ma_knobs[0][0]-6.5, ma_knobs[0][0]+6.5, 13, 36); }   // the MA400's back screw, under the screen's board
  box(W-wall-1.5, W-wall+e, trrs[0]-7.4, trrs[0]+7.4, trrs[1]-9, trrs[1]+9);           // thicker behind the sunk pedal jack
}

module board_mounts() {                        // all under the slope, straight up on the printer
  // footswitch board: four posts
  hang(sx_pos, sx_lift) for (i=[-1,1], j=[-1,1]) translate([i*sx_holes[0]/2, j*sx_holes[1]/2, 0]) difference() {
    union() { cylinder(d=6.4, h=sx_lift+e); translate([0,0,sx_lift-2]) cylinder(d1=6.4, d2=10.4, h=2+e); }
    translate([0,0,-e]) cylinder(d=m3_self, h=9); }
  // expression pedal board: two posts at its holes (front), two rests beside the pins (back)
  hang(ads_pos, ads_lift) for (i=[-1,1]) {
    translate([i*ads_holes/2, -ads_board[1]/2+ads_edge, 0]) difference() { cylinder(d=4.6, h=ads_lift+e); translate([0,0,-e]) cylinder(d=m2_self, h=6.5); }
    translate([i*(ads_board[0]/2-.4), ads_board[1]/2-5, ads_lift/2]) cube([2.8, 4, ads_lift+2*e], center=true); }
  // transformers: four corners each, open sides for the leads; one strap over both
  for (x=trafo_x) hang([x, trafo_yb], 9) for (i=[0,1], j=[0,1]) mirror([i,0,0]) mirror([0,j,0]) {
    translate([trafo[0]/2+.3, trafo[1]/2-3.5, 0]) cube([1.8, 5.6, 9+e]);
    translate([trafo[0]/2-3.5, trafo[1]/2+.3, 0]) cube([5.6, 1.8, 9+e]); }
  hang([(trafo_x[0]+trafo_x[1])/2, trafo_yb], trafo[2]-.6) difference() {
    cylinder(d=7.5, h=trafo[2]-.6+e); translate([0,0,-e]) cylinder(d=insert_hole, h=8); }
  for (t=ties) hang(t, 5) difference() { translate([-3,-5,0]) cube([6, 10, 5+e]); translate([-4,-2.2,2]) cube([8, 4.4, 1.8]); }
}
module names() {                               // engraved 0.5 deep, readable from below
  module word(p, t, z=4) hang(p, .01) mirror([1,0,0]) linear_extrude(.5) text(t, size=z, halign="center", valign="center", font="Arial:style=Bold");
  word(sx_pos, "SWITCHES");  word(ads_pos, "PEDALS");
  word([trafo_x[0], trafo_yb], "L", 7);  word([trafo_x[1], trafo_yb], "R", 7);
}

module groove() {                              // a 45 degree chamfer on each side of the joint, over the whole outside
  o = 3;
  difference() { prism(seam-groove-2, groove+2) offset(delta=o) prof();
    hull() { prism(seam-groove-o, .01) offset(delta=o) prof(); prism(seam, .01) offset(delta=-groove) prof(); } }
  difference() { prism(seam, groove+2) offset(delta=o) prof();
    hull() { prism(seam-.01, .01) offset(delta=-groove) prof(); prism(seam+groove+o-.01, .01) offset(delta=o) prof(); } }
}

module nut(d=6.7, h=3) rotate(30) cylinder(d=d, h=h, $fn=6);

module shell() difference() {
  union() { shell_solid(); board_mounts(); }
  groove();
  names();
  for (x=sx, s=[s0, s0+rows]) on_slope(x, s, -lid-1) cylinder(d=switch_hole, h=lid+2);
  for (n=new_sw) at(n[0], n[1], zl-1) cylinder(d=switch_hole, h=lid+2);
  // screen: drops in from above onto a ledge, on its own tape
  at(scx, g0+glass[1]/2, Hb-glass_pocket) linear_extrude(9) offset(r=1.5) square([glass[0]+.8-3, glass[1]+.8-3], center=true);
  at(scx, g0+glass[1]/2, zl-1) translate([-board[0]/2, -board[1]/2, 0]) cube([board[0], board[1], 9]);
  box(25, 94, 70, g0+glass[1]/2+board[1]/2+1, zl-1, Hb);                           // the green terminals reach 1 mm further
  // ToneX: opening, a pocket in the back wall, and a slot its guitar jack slides up in; the base fills the slot
  hull() { box(tx0+1, tx0+1+tonex_win[0], 4.5, 4.5+tonex_win[1], zl-1, Hb-1);
           box(tx0, tx0+2+tonex_win[0], 3.5, 5.5+tonex_win[1], Hb, Hb+1); }
  box(tx0-.4, tx0+tonex[0]+.4, skin, 10, -1, base+tl+tonex[2]+.4);
  at(jx, -1, jz) rotate([90,0,0]) cylinder(d=tonex_hole, h=wall+2);
  box(jx-tonex_hole/2, jx+tonex_hole/2, -1, wall+1, -1, jz);
  for (p=screws) at(p[0], p[1], base-e) cylinder(d=insert_hole, h=8);
  // back: 9 V, XLR L, XLR R, ground lift
  back_hole(dc[0], dc[1], dc_hole);  at(dc[0], 2, dc[1]) rotate([90,0,0]) cylinder(d=15, h=3);   // wall 2 mm thick here
  for (q=xlr) { back_hole(q[0], q[1], xlr_hole);
    for (s=[-1,1]) at(q[0] + s*xlr_screws[0]/2, -1, q[1] - s*xlr_screws[1]/2) rotate([90,0,0]) cylinder(d=3.3, h=wall+2); }
  back_hole(lift[0], lift[1], lift_hole);
  // left: a slot for the in-ear plug's barrel, open down to the base so the MA400's plate can go under the feet with the plug in. Right: ToneX USB door and the expression pedals' jack, sunk 1.5 mm
  hull() for (z=[mon_z-mon_play, mon_z+mon_play]) at(-1, mon_yb, z) rotate([0,90,0]) cylinder(d=mon_w, h=wall+2);
  box(-1, wall+1, mon_yb-mon_w/2, mon_yb+mon_w/2, -1, mon_z);
  box(W-wall-1, W+1, usb[0], usb[1], usb[2], usb[3]);
  at(W-9, trrs[0], trrs[1]) rotate([0,90,0]) cylinder(d=trrs_hole, h=10);
  at(W-1.5, trrs[0], trrs[1]) rotate([0,90,0]) cylinder(d=14, h=3);
  for (k=ma_knobs) at(-1, k[0], k[1]) rotate([0,90,0]) cylinder(d=m4_insert, h=k[2]+1);
  for (k=knobs) at(W-9, k[0], k[1]) rotate([0,90,0]) cylinder(d=m4_insert, h=10);
  // joint bolts, M3 x 10 cap screws: heads on the right and on the slope side, nuts in pockets on the other
  for (q=lr_bolts) {
    at(seam-fl-1, q[0], q[1]) rotate([0,90,0]) cylinder(d=3.4, h=2*fl+2);
    at(seam-fl-.5, q[0], q[1]) rotate([0,90,0]) nut();
  }
  for (q=bend_bolts) {
    at(q[0], kb-fl-1, q[1]) rotate([90,0,0]) cylinder(d=3.4, h=2*fl+2);
    at(q[0], kb-fl-.5, q[1]) rotate([90,0,0]) nut();
  }
}

module base_plate() {
  difference() {
    linear_extrude(base) plan();
    for (p=screws) at(p[0], p[1], -e) { cylinder(d=3.4, h=base+1); cylinder(d1=6.6, d2=3.4, h=1.8); }
    for (i=[0:3]) at(tx0+17+i*12, tyc+12, -1) translate([-1.5,0,0]) cube([3, 24, base+2]);       // air under the ToneX
    for (i=[0:5]) at(scx-9+i*10, 56, -1) translate([-1.5,0,0]) cube([3, 32, base+2]);           // and the screen's board
    for (f=feet) at(f[0], f[1], -1) cylinder(d=17, h=1.4);                         // shallow marks for the rubber feet
  }
  for (i=[0,1], j=[0,1]) {                     // the ToneX stands on four corner blocks
    X = tx0 + i*tonex[0];  Y = tyc + (j*2-1)*tonex[1]/2;  u = i ? -1 : 1;  v = j ? -1 : 1;
    box(min(X, X+u*14), max(X, X+u*14), min(Y, Y+v*12) + (j ? 0 : 1.8), max(Y, Y+v*12), base-e, base+tl);
  }
  // lips in front of it and at its USB end; the back wall and its own jack hold the rest
  for (x=[tx0+4, tx0+80]) box(x, x+10, tyc+tonex[1]/2+.6, tyc+tonex[1]/2+2.6, base-e, base+tl+6);
  for (x=[tx0+4, tx0+80]) box(x, x+10, tyc+tonex[1]/2-3, tyc+tonex[1]/2+2.6, base-e, base+tl);
  box(tx0+tonex[0]+.6, tx0+tonex[0]+2.6, tyc-7, tyc+7, base-e, base+tl+4);
  // fills the slot under the guitar jack
  difference() { box(jx-tonex_hole/2+.2, jx+tonex_hole/2-.2, 0, skin-.15, base-e, jz-3); at(jx, -1, jz) rotate([90,0,0]) cylinder(d=tonex_hole, h=9); }
}

module usb_door() {                            // pushes into the right wall's opening from outside
  w = usb[1]-usb[0];  h = usb[3]-usb[2];
  translate([-w/2-2, 0, 0]) cube([w+4, h+2, 2]);
  difference() {
    translate([-w/2+.25, .25, 0]) cube([w-.5, h-.5, 2+wall]);
    translate([-w/2+2.25, 2.25, 2]) cube([w-4.5, h-4.5, 10]);
  }
  for (s=[-1,1]) translate([s*(w/2-.25), h/2, 2+wall-1]) scale([.35,6,1]) sphere(r=1, $fn=24);
}

module trafo_strap() {                         // M3 x 8 in the middle, a bit of foam under each end
  l = trafo_x[1]-trafo_x[0]+trafo[0]-2;
  difference() { translate([-l/2,-5,0]) cube([l, 10, 3]); translate([0,0,-1]) cylinder(d=3.4, h=9); }
}

module rbox(x0, x1, yb0, yb1, z0, z1, q=4) at(x0, yb1, z0) linear_extrude(z1-z0) offset(r=q) offset(delta=-q) square([x1-x0, yb1-yb0]);
module pedal_holes(x) {                        // the pedal's own bottom screws go up through the plate, washers in the recesses
  for (s=ped_screws, i=[-1,1]) at(x+ped[0]/2+i*s[0], ped_yb+ped[1]-s[1], -9) { cylinder(d=5, h=20); cylinder(d=9, h=7.5); }
  rbox(x+ped[0]/2+ped_bump[0]-ped_bump[2]/2, x+ped[0]/2+ped_bump[0]+ped_bump[2]/2,
       ped_yb+ped[1]-ped_bump[1]-ped_bump[3]/2, ped_yb+ped[1]-ped_bump[1]+ped_bump[3]/2, -9, 9);
}
module pedal_plate() {                         // underside 2 mm above the floor: thin rubber feet or strips
  back = ped_yb-6.5;
  difference() {
    union() {
      rbox(203, W+12, 4, D-4, -3, 0);                                              // goes under the box, around its two right feet
      rbox(W+.4, pend+2.5, back, D, -3, 0);
      box(W+.4, p1-.5, back+4, D-4, -3, deck1);                                    // between the box and pedal 1
      box(p1+ped[0]+.5, p2-.5, back+4, D-4, -3, deck2);                            // between the pedals, the splice goes on top
      for (y=[[back, 6, 9], [D-9.5, 9.5, 6]]) rbox(W+.4, pend+2.5, y[0], y[0]+y[1], -3, y[2], 2);   // rails along both ends
      rbox(pend+.5, pend+2.5, back, D, -3, 5, .9);
      box(W+.4, W+8.4, knobs[0][0]-16, knobs[0][0]+16, 0, 27.5);                   // what the back thumb screw holds
      for (y=[knobs[0][0]-16, knobs[0][0]+13]) hull() { box(W+8, W+8.4, y, y+3, 0, 24); box(W+8, W+20, y, y+3, 0, deck1); }
      box(W+.4, W+8.4, knobs[1][0]-7.5, knobs[1][0]+17, 0, 16.5);                  // and the front one, low enough for the cable
      for (y=[knobs[1][0]+9.5, knobs[1][0]+14]) hull() { box(W+8, W+8.4, y, y+3, 0, 15); box(W+8, W+20, y, y+3, 0, deck1); }
    }
    box(W+8.4, W+21, knobs[1][0]-9, knobs[1][0]+9, 0, 30);                         // room for its knob, up to 16 mm
    for (f=feet) if (f[0] > 200) at(f[0], f[1], -9) cylinder(d=18.5, h=20);
    for (k=knobs) at(W-1, k[0], k[1]) rotate([0,90,0]) cylinder(d=4.6, h=20);
    box(p1+ped[0]+.5, p2-.5, -9, 300, deck2, 30);                                  // flat for the splice
    for (q=splice_screws) at(q[0], q[1], -9) cylinder(d=insert_hole, h=20);
    for (x=[p1, p2]) pedal_holes(x);
  }
}
module ma_plate() {                            // the MA400 stays on it, on Velcro; thumb screws hold it to the box
  y0 = ma_back - 3.4;  y1 = ma_back + ma[1] + 3.4;  x0 = -ma[0] - 3.4;
  difference() {
    union() {
      rbox(-12, 47, 4, D-4, -3, 0);                                                // goes under the box, around its two left feet
      rbox(-26, 0, 17.5, 170, -3, 0);  rbox(x0, 0, y0, y1, -3, 0);
      for (y=[y0, y1-3]) rbox(x0, -.4, y, y+3, -3, 4, 1.4);                        // low lips, under its sockets
      rbox(x0, x0+2.6, y0, y1, -3, 6, 1.2);
      box(-9.4, -.4, 17.5, 41.5, -1, 27.5);                                            // back screw
      for (y=[17.5, 21.5]) hull() { box(-9.4, -9, y, y+2.6, -1, 24); box(-22, -9, y, y+2.6, -1, 0); }
      box(-9.4, -.4, 144.5, 168, -1, 27.5);                                        // front screw
      for (y=[160.5, 165]) hull() { box(-9.4, -9, y, y+3, -1, 24); box(-22, -9, y, y+3, -1, 0); }
    }
    for (f=feet) if (f[0] < 40) at(f[0], f[1], -9) cylinder(d=18.5, h=20);
    for (k=ma_knobs) at(-20, k[0], k[1]) rotate([0,90,0]) cylinder(d=4.6, h=25);
    box(-92, -17, ma_back+10, ma_back+48, -1.5, 5);                                // the Velcro sits in here
  }
}
splice_screws = [for (x=[pj-11, pj+11], y=[34, 80, 126, 170]) [x, y]];
module pedal_splice() difference() {           // joins the halves; 8 x M3 x 10 countersunk from above
  rbox(p1+ped[0]+1, p2-1, ped_yb-6, D-.5, deck2, deck2+splice, 3);
  for (q=splice_screws) at(q[0], q[1], deck2-1) { cylinder(d=3.4, h=20); translate([0,0,1+splice-1.8]) cylinder(d1=3.4, d2=6.6, h=1.8+e); }
}
module pedal_half(first) intersection() { pedal_plate(); box(first ? 0 : pj+.1, first ? pj-.1 : 999, -9, 300, -9, 90); }

// the pieces, and how each lies on the printer's bed
cut = kb + .2;                                 // the bend joint, just off the crease so neither piece ends in a sliver
module piece(left, deck) intersection() {
  shell();
  box(left ? -1 : seam, left ? seam : W+1, deck ? -1 : cut, deck ? cut : D+1, -1, Hb+1);
}
module deck_bed()  translate([0, D, Hb]) rotate([180,0,0]) children();
module slope_bed() translate([0, 0, Hb*cos(a) - (D-kb)*sin(a)]) rotate([180-a,0,0]) children();
module bhalf(l) intersection() { base_plate(); translate([l ? -1 : base_seam, -1, -1]) cube([l ? base_seam+1 : W, D+2, 30]); }

if (part=="deck_left")   deck_bed() piece(true, true);
if (part=="deck_right")  translate([-seam,0,0]) deck_bed() piece(false, true);
if (part=="slope_left")  slope_bed() piece(true, false);
if (part=="slope_right") translate([-seam,0,0]) slope_bed() piece(false, false);
if (part=="base_left")   bhalf(true);
if (part=="base_right")  translate([-base_seam,0,0]) bhalf(false);
if (part=="usb_door")    usb_door();
if (part=="trafo_strap") trafo_strap();
if (part=="ma400_plate")   translate([ma[0]+3.4, 0, 3]) ma_plate();
if (part=="pedal_plate_a") translate([-203, 0, 3]) pedal_half(true);
if (part=="pedal_plate_b") translate([-pj, 0, 3]) pedal_half(false);
if (part=="pedal_splice")  translate([-p1-ped[0], 0, -deck2]) pedal_splice();
if (part=="pedals_plate")  { pedal_half(true); pedal_half(false); }
if (part=="splice_in_place") pedal_splice();
if (part=="shell")       shell();
if (part=="base")        base_plate();
if (part=="ma_in_place") ma_plate();
// small test prints: the transformers and the switch board, and the pedal board with the pedal jack's piece of wall
if (part=="test_left")  slope_bed() intersection() { shell(); box(28, 122, 113, 153, base, Hb); }
if (part=="test_right") translate([-180,0,0]) slope_bed() intersection() { shell(); box(180, W+1, 113, 157, base, Hb); }
// a thin card with the pedal's outline and holes, to hold against the bottom of a pedal
if (part=="test_pedal") translate([-p1, ped_yb+ped[1]-D, 0]) difference() { rbox(p1, p1+ped[0], ped_yb, ped_yb+ped[1], 0, 1.2, 9); pedal_holes(p1); }

module strap_in_place() hang([(trafo_x[0]+trafo_x[1])/2, trafo_yb], trafo[2]+3.2) trafo_strap();
module assembly() { color("#46525d") shell(); color("#8a949c") base_plate(); color("#c4521f") strap_in_place(); }
if (part=="assembly") { assembly(); color("#c4521f") ma_plate(); }
if (part=="exploded") {
  color("#4f6475") translate([-14, 22, 30]) piece(true, true);
  color("#6f8aa0") translate([ 14, 22, 30]) piece(false, true);
  color("#6f8aa0") translate([-14, -16, 18]) piece(true, false);
  color("#4f6475") translate([ 14, -16, 18]) piece(false, false);
  color("#c9c2b4") translate([0, 0, -26]) base_plate();
  color("#c4521f") translate([-40, 0, -26]) ma_plate();
}

// stand-ins for the real parts, to look at and to check that everything clears
module p_screen() {
  color("#0b0d10") at(scx, g0+glass[1]/2, Hb-1.5) cube([glass[0], glass[1], 1.98], center=true);
  color("#1c5f95") at(scx, g0+glass[1]/2, Hb-7.5) cube([107, 69, 9.98], center=true);
  color("#b9bec2") box(75, 98, 8.6, 38, Hb-15.9, Hb-12.55);
  color("#2f9e44") box(27, 92, 54, 78.1, Hb-20.5, Hb-12.55);
  color("#222") box(116, 141, 38, 50, Hb-17, Hb-9.5);
}
module p_switches() { color("#17191b") all_switches(); }
module p_tonex() {
  color("#17191b") box(tx0, tx0+tonex[0], tyc-tonex[1]/2, tyc+tonex[1]/2, base+tl+.05, base+tl+tonex[2]);
  color("#d5dade") at(jx, skin, jz) rotate([-90,0,0]) cylinder(d=9.4, h=5);
  color("#c9ced2") { at(tx0+33, tyc, base+tl+tonex[2]) cylinder(d=19, h=15);  at(tx0+76, tyc, base+tl+tonex[2]) cylinder(d=12, h=18);
    for (k=[[14,-11],[10,0],[14,11]]) at(tx0+k[0], tyc+k[1], base+tl+tonex[2]) cylinder(d=7, h=11); }
}
module p_plug() color("#c79f3a") at(tx0+tonex_out, tyc+tonex[1]/2+.1, jz) { rotate([90,0,0]) cylinder(d=11, h=15);
  translate([0,-15,0]) rotate([0,12,0]) { sphere(d=12); rotate([0,90,0]) cylinder(d=12, h=46); } }
module p_usb() color("#6b3fa0") box(tx0+tonex[0]+.1, tx0+tonex[0]+8, 14, 40, 14, 27);
module p_sockets() {
  color("#222") for (q=xlr) at(q[0], wall+.1, q[1]) rotate([90,0,0]) cylinder(d=23, h=22);
  color("#c0392b") at(lift[0], wall+.1, lift[1]) rotate([90,0,0]) cylinder(d=12, h=22);
  color("#c0392b") at(dc[0], 2+.1, dc[1]) rotate([90,0,0]) cylinder(d=14, h=20);
  color("#d5dade") at(W-18.5-1.5, trrs[0], trrs[1]) rotate([0,90,0]) { cylinder(d=9, h=20); translate([0,0,13]) cylinder(d=12.8, h=2.4, $fn=6); translate([0,0,18.52]) cylinder(d=11, h=2); }
}
module p_boards() {
  color("#c0392b") hang(sx_pos, sx_lift+1.62) translate([-sx_board[0]/2, -sx_board[1]/2, 0]) cube([sx_board[0], sx_board[1], 1.6]);
  color("#333") hang(sx_pos, sx_lift+1.64+14) for (y=[-1,1]) translate([-12.7, y*8.9-2.5, 0]) cube([25.4, 5, 14]);       // jumper plugs
  color("#1f4fa0") hang(ads_pos, ads_lift+1.62) translate([-ads_board[0]/2, -ads_board[1]/2, 0]) cube([ads_board[0], ads_board[1], 1.6]);
  color("#333") hang(ads_pos, ads_lift+1.64+14) translate([-12.7, 6.1-1.3, 0]) cube([25.4, 2.6, 14]);
  color("#e8c93a") for (x=trafo_x) hang([x, trafo_yb], trafo[2]+.1) translate([-trafo[0]/2, -trafo[1]/2, 0]) cube(trafo);
}
module p_cable() color("#101214") for (P=[[[222,54.6,11],[226,64,8],[222,90,8]], [[222,90,8],[220,118,8],[218,136,8],[205,148,8]], [[205,148,8],[120,148,8]], [[120,148,8],[80,148,8]]])
  for (i=[0:len(P)-2]) hull() for (q=[P[i],P[i+1]]) at(q[0], q[1], q[2]) sphere(d=8, $fn=20);
if (part=="parts") { p_screen(); p_switches(); p_tonex(); p_plug(); p_usb(); p_sockets(); p_boards(); strap_in_place(); }
module p_pedal(x) { color("#a0664a") at(x, ped_yb+ped[1], .05) cube([ped[0], ped[1], 30]);
  color("#1a1c1e") at(x+4, ped_yb+ped[1]-4, 30) rotate([9,0,0]) cube([ped[0]-8, ped[1]-8, 9]); }
module p_knobs() color("#c4521f") for (k=knobs) at(W+8.5, k[0], k[1]) rotate([0,90,0]) cylinder(d=16, h=10);
module p_wire(P, d) for (i=[0:len(P)-2]) hull() for (q=[P[i],P[i+1]]) at(q[0], q[1], q[2]) sphere(d=d, $fn=16);
module p_trrs_plug() color("#101214") {        // right-angle plug pointing to the front; its cable turns back into pedal 1
  at(W+.6, trrs[0], trrs[1]) { rotate([0,90,0]) cylinder(d=9, h=15); translate([4,-18,-4]) cube([8,18,8]); }
  p_wire(concat([[W+8.6, trrs[0]+17, trrs[1]]], [for (u=[0:15:90]) [W+17.6-9*cos(u), trrs[0]+18+9*sin(u), trrs[1]]],
    [[W+20, ped_wire[0], trrs[1]], [p1-2.1, ped_wire[0], ped_wire[1]]]), 3.8);
  p_wire([[p1+ped[0]+2.1, ped_wire[0], ped_wire[1]], [p2-2.1, ped_wire[0], ped_wire[1]]], 3.8); }
module p_ma() { color("#b9bec2") at(-ma[0]-.5, ma_back+ma[1], .02) cube(ma);
  color("#3a3d40") for (x=[-37.5,-18.5]) at(x, ma_back+40, ma[2]) cylinder(d=14, h=15); }
module p_ma_plugs() { color("#2b2b2b") { at(-79, ma_back+ma[1]+.1, 15) rotate([90,0,0]) cylinder(d=13, h=28);      // phones
  }
  color("#c79f3a") at(-.5-ma_in[0], ma_back-.1, mon_z) { rotate([-90,0,0]) cylinder(d=13, h=mon_plug[1]);
    translate([-8, mon_plug[1]-7.5, -7.5]) cube([16, 15, 15]); }
  color("#17191b") at(-4, mon_yb, mon_z) rotate([0,90,0]) cylinder(d=mon_plug[0], h=30);                          // its barrel, through the wall
}
module p_ma_knobs() color("#c4521f") for (k=ma_knobs) at(-9.5, k[0], k[1]) rotate([0,-90,0]) cylinder(d=16, h=10);
module p_feet() color("#0c0d0e") for (f=feet) at(f[0], f[1], -foot) cylinder(d1=14, d2=16, h=foot-.02);
if (part=="pedal_parts") { p_pedal(p1); p_pedal(p2); p_knobs(); p_trrs_plug(); p_feet(); }
if (part=="ma_plug") p_ma_plugs();
if (part=="ma_parts") { p_ma(); p_ma_plugs(); p_ma_knobs(); }
if (part=="cable") p_cable();
if (part=="tonex") p_tonex();
if (part=="inside") { color("#8fa3b3") shell(); p_screen(); p_switches(); p_tonex(); p_plug(); p_sockets(); p_boards(); p_cable(); color("#c4521f") strap_in_place(); }
echo(W=W, D=D, Hf=Hf, kb=kb, tl=tl, jx=jx, jz=jz, ma_back=ma_back);
module bushing() { color("#8d959b") cylinder(d=17, h=2.5, $fn=6); color("#aab2b8") cylinder(d=12, h=4.3); color("#dfe4e7") translate([0,0,4.3]) cylinder(d=10, h=10.7); }
if (part=="look") { color("#55636f") shell(); color("#2b333a") base_plate(); p_screen(); p_tonex(); color("#c4521f") box(W, W+2, usb[0]-2, usb[1]+2, usb[2]-2, usb[3]);
  for (i=[0:3], s=[s0, s0+rows]) on_slope(sx[i], s) bushing();  for (n=new_sw) at(n[0], n[1], Hb) bushing();
  color("#101214") for (q=xlr) at(q[0], 0, q[1]) rotate([-90,0,0]) { translate([-13,-15.5,0]) cube([26,31,2]); }
  color("#0c0d0e") for (f=feet) at(f[0], f[1], -foot) cylinder(d1=14, d2=16, h=foot+.4);
  color("#d5dade") at(W-1.5, trrs[0], trrs[1]) rotate([0,90,0]) difference() { cylinder(d=11, h=2); translate([0,0,.5]) cylinder(d=3.6, h=9); }
  color("#d5dade") at(jx, skin, jz) rotate([-90,0,0]) difference() { cylinder(d=13, h=2.5, $fn=6); translate([0,0,-1]) cylinder(d=6.5, h=9); } }
module look() { color("#55636f") shell(); color("#2b333a") base_plate(); p_screen(); p_tonex(); color("#c4521f") box(W, W+2, usb[0]-2, usb[1]+2, usb[2]-2, usb[3]);
  for (i=[0:3], s=[s0, s0+rows]) on_slope(sx[i], s) bushing();  for (n=new_sw) at(n[0], n[1], Hb) bushing(); p_feet(); }
if (part=="unit") { look(); color("#2b333a") { ma_plate(); pedal_half(true); pedal_half(false); } color("#46525d") pedal_splice();
  p_pedal(p1); p_pedal(p2); p_knobs(); p_trrs_plug();
  p_ma(); p_ma_plugs(); p_ma_knobs(); }
