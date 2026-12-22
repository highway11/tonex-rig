// ToneX rig enclosure, sloped version: the screen and the ToneX on a flat back deck, the 8 footswitches
// on an 11 degree slope in front. The top prints in 4 pieces (deck and slope, each left and right) that
// bolt together; a V-groove along the left/right joint makes it look like a design line.
//
// x = from the left side, yb = from the BACK edge, z = up from the floor. All sizes in mm.
// Render one part:  openscad -D part="\"deck_left\"" -o deck_left.stl rig-sloped.scad

part = "assembly";   // deck_left, deck_right, slope_left, slope_right, base_left, base_right, screen_bar, usb_door,
                     // assembly, exploded, parts, shell, base

/* [Measure these on the real parts before printing] */
switch_hole   = 12.5;    // footswitch thread 12 mm
switch_depth  = 24;      // below the panel, wires included (measured)
switch_up     = 15;      // how far they stick out above the panel
tonex         = [94, 38, 33];   // ToneX One body: length, width at the base (measured), height
tonex_gap     = 1;       // between the ToneX's top and the deck: a strip of foam takes it up
tonex_win     = [92, 36];       // opening over the ToneX, a little smaller than the body (cardboard test)
tonex_out     = 38;      // knob end to the output jack (front side), from a photo
tonex_in      = 60;      // knob end to the input jack (back side), from a photo
jack_hole     = 9.7;     // guitar input, 3/8" thread
dc_hole       = 8.2;     // 9 V socket: Switchcraft 721A, 5/16"-32 thread
lift_hole     = 6.4;     // ground lift toggle
pedal_hole    = 8;       // wires to the expression pedals
xlr_hole      = 24;      // Neutrik D-size socket
xlr_screws    = [19, 24];
insert_hole   = 4.0;     // M3 heat-set insert
screen_turned = false;   // false: the board's screw terminals face the player. true: they face the back

/* [Left end: MA400 tray bolts and the in-ear cable] */
tray_bolts  = [60, 150];  tray_bolt_z = 18;
mon_yb = 32;  mon_z = 14;  mon_hole = 12.2;   // grommet, Essentra 498094

/* [Box] */
pitch = 80;  edge = 20;          // switch to switch, outer switches to the side
rows  = 72;                      // back row to front row, along the slope
a     = 11;                      // slope angle
s0    = 14;                      // bend to the back row, along the slope
sf    = 17;                      // front row to the front edge, along the slope
Hb    = 52;                      // deck height
g0    = 8;                       // back edge to the screen glass
wall = 3;  lid = 4;  base = 3;  r = 6;
seam      = 156;                 // left/right joint: between DELAY and TREM, between the screen and the ToneX
groove    = 1;                   // V-groove along it: 2 wide, 1 deep
fl = 5;  fd = 12;                // joint flanges: thickness each side, depth inside the walls and top
base_seam = 120;                 // the base's own joint, away from the top's

/* [Screen: from Waveshare's drawing] */
glass = [112.4, 75.1];  view = [95.54, 54.36];  view_top = 8.43;
pcb_hole_x = 92;  pcb_hole_y = 50;  pcb_hole_top = 6.9;  pcb_back = 9.7;
board = [107, 69];               // module behind the glass (cardboard test)

W   = 2*edge + 3*pitch;
sx  = [for (i=[0:3]) edge + i*pitch];
kb  = g0 + glass[1] + 7;                       // the bend, from the back edge
L   = s0 + rows + sf;                          // slope length
D   = kb + L*cos(a);
Hf  = Hb - L*sin(a);
zl  = Hb - lid;                                // underside of the deck
scx = 84;                                      // screen centre x
tx0 = 172;  tyc = 50;                          // ToneX lying sideways: knob end x, centre yb
tl  = zl - base - tonex[2] - tonex_gap;        // what the ToneX stands on
view_c = g0 + (screen_turned ? glass[1] - view_top - view[1]/2 : view_top + view[1]/2);
holes_yb = [for (i=[0,1]) screen_turned ? g0 + glass[1] - pcb_hole_top - i*pcb_hole_y : g0 + pcb_hole_top + i*pcb_hole_y];
bar_x = [scx - pcb_hole_x/2, scx + pcb_hole_x/2];
bar_z = zl - pcb_back - 6;                     // top of the screen bars
bar_yb = [8, 86];                              // their screws
low_z = 24;
backs = [[14, dc_hole], [36, lift_hole], [66, xlr_hole], [118, xlr_hole], [140, jack_hole]];   // x, hole
xlr_x = [66, 118];
usb = [tyc - 20, tyc + 20, 8, 42];            // right wall door: yb from, to, z from, to
posts = [[6,50], [48,6], [100,6],  [170,6], [W-7,7], [W-7,76],
         [7,140], [6,D-6], [60,D-7], [100,140], [140,D-7],  [210,140], [W-7,140], [W-6,D-6], [220,D-7]];
function sy(s) = kb + s*cos(a);
function sz(s) = Hb - s*sin(a);
function under(yb, t) = Hb - (yb > kb ? (yb-kb)*tan(a) : 0) - t/(yb > kb ? cos(a) : 1);   // t below the top
lr_bolts   = [[9, 15], [35, under(35, lid+fd/2)], [70, under(70, lid+fd/2)],                   // yb, z
              [120, under(120, lid+fd/2)], [165, under(165, lid+fd/2)], [D-9, 15]];
bend_bolts = [[8, 15], [60, zl-fd/2], [140, zl-fd/2], [220, zl-fd/2], [W-8, 15]];               // x, z
$fn = 48;  e = 0.01;

module at(x, yb, z=0) translate([x, D-yb, z]) children();
module box(x0, x1, yb0, yb1, z0, z1) translate([x0, D-yb1, z0]) cube([x1-x0, yb1-yb0, z1-z0]);
module on_slope(x, s, dz=0) at(x, sy(s), sz(s)) rotate([a,0,0]) translate([0,0,dz]) children();
module prism(x0=0, len=W) translate([x0,0,0]) rotate([90,0,90]) linear_extrude(len) children();   // 2D (y, z) along x
module prof() polygon([[0,0], [D,0], [D,Hb], [D-kb,Hb], [0,Hf]]);                              // side view, front at 0
module core2d(t, w) polygon([[w,-1], [D-w,-1], [D-w,Hb-t],
  [(Hb - t - Hf + t/cos(a))/tan(a), Hb-t], [w, Hf + w*tan(a) - t/cos(a)]]);
module plan(w=0) { rr = max(r-w, .5); offset(r=rr) offset(delta=-w-rr) square([W, D]); }
module outer() intersection() { prism() prof(); translate([0,0,base]) linear_extrude(Hb) plan(); }
module core(t, w) intersection() { prism(-1, W+2) core2d(t, w); translate([0,0,-2]) linear_extrude(Hb+4) plan(w); }
module bevel(w, h, t, b) hull() {             // hole, wider at the top by b on each side
  translate([-w/2, -h/2, -e]) cube([w, h, e]);
  translate([-w/2, -h/2, t-b]) cube([w, h, e]);
  translate([-w/2-b, -h/2-b, t]) cube([w+2*b, h+2*b, e]);
}
module back_hole(x, z, d) at(x, -1, z) rotate([90,0,0]) linear_extrude(wall+2)
  if (d > 12) intersection() {                // big holes get a flat top for printing upside down, under the flange
    hull() { circle(d=d); translate([0, -d/sqrt(2)]) square(.1, center=true); }
    translate([-d, -15]) square([2*d, 2*d]);
  } else circle(d=d);

// room the parts need, kept clear of posts and flanges
module keepout() {
  for (x=sx, s=[s0, s0+rows]) on_slope(x, s, -lid-switch_depth-2) cylinder(d=22, h=switch_depth+2);
  box(scx-glass[0]/2-2.5, scx+glass[0]/2+2.5, g0-2.5, g0+glass[1]+2.5, zl-3.5, zl+e);         // glass and its rim
  at(scx, g0+glass[1]/2, zl-pcb_back-1) translate([-board[0]/2-.5, -board[1]/2-.5, 0]) cube([board[0]+1, board[1]+1, pcb_back+1]);
  box(tx0-1, tx0+tonex[0]+1, tyc-tonex[1]/2-1, tyc+tonex[1]/2+1, base+tl, zl+e);              // ToneX
}

module shell_solid() {
  difference() { outer(); core(lid, wall); }
  intersection() {
    outer();
    difference() {
      union() {
        for (p=posts) at(p[0], p[1], base) cylinder(d=9, h=Hb);
        intersection() {                                   // joint flanges, inside the walls and the top
          difference() { core(lid, wall); core(lid+fd, wall+fd); }
          union() { translate([seam-fl, -1, -1]) cube([2*fl, D+2, Hb+2]); box(-1, W+1, kb-fl, kb+fl, -1, Hb+1); }
        }
        for (y=tray_bolts) at(wall-e, y, tray_bolt_z) rotate([0,90,0]) cylinder(d=9, h=8);
        for (x=bar_x) {                                    // what the screen bars screw to
          box(x-4, x+4, wall-e, 11, bar_z, zl-3.6);                // narrow enough to clear XLR R
          box(x-4.5, x+4.5, 82, kb-.3, bar_z, zl-3.6);
          box(x-4.5, x+4.5, g0+glass[1]+2.6, kb-.3, zl-3.7, zl+e);
        }
      }
      keepout();
    }
  }
  difference() {                                           // rim that locates the glass under the deck
    at(scx, g0+glass[1]/2, zl-3) translate([-glass[0]/2-2, -glass[1]/2-2, 0]) cube([glass[0]+4, glass[1]+4, 3+e]);
    at(scx, g0+glass[1]/2, zl-4) translate([-glass[0]/2-.4, -glass[1]/2-.4, 0]) cube([glass[0]+.8, glass[1]+.8, 5]);
    for (q=[0,90]) at(scx, g0+glass[1]/2, zl-4) rotate(q) translate([-25,-100,0]) cube([50,200,4]);
  }
}

module groove() {                              // a 45 degree chamfer on each side of the joint
  o = 3;                                       // the cutters reach past the surface, so no faces coincide
  union() {                                    // the two halves meet at the seam and merge into one cutter
    difference() { prism(seam-groove-2, groove+2) offset(delta=o) prof();
      hull() { prism(seam-groove-o, .01) offset(delta=o) prof(); prism(seam, .01) offset(delta=-groove) prof(); } }
    difference() { prism(seam, groove+2) offset(delta=o) prof();
      hull() { prism(seam-.01, .01) offset(delta=-groove) prof(); prism(seam+groove+o-.01, .01) offset(delta=o) prof(); } }
  }
}

module shell() difference() {
  shell_solid();
  groove();
  for (x=sx, s=[s0, s0+rows]) on_slope(x, s, -lid-1) cylinder(d=switch_hole, h=lid+2);
  at(scx, view_c, zl) bevel(view[0]+2, view[1]+2, lid, 3);
  at(tx0+tonex[0]/2, tyc, zl) bevel(tonex_win[0], tonex_win[1], lid, 1.5);
  for (p=posts) at(p[0], p[1], base-e) cylinder(d=insert_hole, h=8);
  for (x=bar_x, y=bar_yb) at(x, y, bar_z-e) cylinder(d=insert_hole, h=7);
  // back: 9 V, ground lift, XLR L, XLR R, guitar input
  for (b=backs) back_hole(b[0], low_z, b[1]);
  for (x=xlr_x, s=[-1,1]) at(x + s*xlr_screws[0]/2, -1, low_z - s*xlr_screws[1]/2) rotate([90,0,0]) cylinder(d=3.3, h=wall+2);
  at(backs[0][0], 2, low_z) rotate([90,0,0]) cylinder(d=15, h=3);    // wall 2 mm thick at the 9 V socket
  // left side: tray bolts and the in-ear cable
  for (y=tray_bolts) at(-1, y, tray_bolt_z) rotate([0,90,0]) cylinder(d=insert_hole, h=wall+7);
  at(-1, mon_yb, mon_z) rotate([0,90,0]) cylinder(d=mon_hole, h=wall+2);
  // right side: the ToneX's USB door and the pedal wires
  box(W-wall-1, W+1, usb[0], usb[1], usb[2], usb[3]);
  at(W-wall-1, 125, 18) rotate([0,90,0]) cylinder(d=pedal_hole, h=wall+2);
  // joint bolts, M3 x 10 cap screws: head on the left / deck side, nut in a pocket on the other
  for (q=lr_bolts) {
    at(seam-fl-1, q[0], q[1]) rotate([0,90,0]) cylinder(d=3.4, h=2*fl+2);
    at(seam+fl-2.5, q[0], q[1]) rotate([0,90,0]) rotate(30) cylinder(d=6.7, h=3, $fn=6);
  }
  for (q=bend_bolts) {
    at(q[0], kb-fl-1, q[1]) rotate([90,0,0]) cylinder(d=3.4, h=2*fl+2);
    at(q[0], kb+fl-2.5, q[1]) rotate([90,0,0]) rotate(30) cylinder(d=6.7, h=3, $fn=6);
  }
}

module base_plate() {
  difference() {
    linear_extrude(base) plan();
    for (p=posts) at(p[0], p[1], -e) { cylinder(d=3.4, h=base+1); cylinder(d1=6.6, d2=3.4, h=1.8); }
    for (i=[0:5]) at(tx0+17+i*12, tyc+12, -1) translate([-1.5,0,0]) cube([3, 24, base+2]);       // air under the ToneX
    for (i=[0:6]) at(scx-30+i*10, 70, -1) translate([-1.5,0,0]) cube([3, 40, base+2]);           // and the controller
  }
  // the ToneX stands on four corner blocks, held by L-shaped lips
  for (i=[0,1], j=[0,1]) {
    X = tx0 + i*tonex[0];  Y = tyc + (j*2-1)*tonex[1]/2;  u = i ? -1 : 1;  v = j ? -1 : 1;   // u, v point inwards
    box(min(X, X+u*14), max(X, X+u*14), min(Y, Y+v*12), max(Y, Y+v*12), base-e, base+tl);
    box(min(X-u*.6, X-u*2.6), max(X-u*.6, X-u*2.6), min(Y-v*2.6, Y+v*10), max(Y-v*2.6, Y+v*10), base-e, base+tl+6);
    box(min(X-u*2.6, X+u*10), max(X-u*2.6, X+u*10), min(Y-v*.6, Y-v*2.6), max(Y-v*.6, Y-v*2.6), base-e, base+tl+6);
  }
}

module screen_bar() {        // two of these; pegs go into the board's corner holes from below
  Lb = bar_yb[1] - bar_yb[0];
  difference() {
    union() {
      hull() for (y=[0, Lb]) translate([0,y,0]) cylinder(d=9, h=4);
      for (h=holes_yb) translate([0, h-bar_yb[0], 0]) { cylinder(d=6, h=4+6-.3); cylinder(d=2.3, h=4+6+1.2); }
    }
    for (y=[0, Lb]) translate([0,y,-1]) cylinder(d=3.4, h=6);
  }
}

module usb_door() {          // pushes into the right wall's opening from outside
  w = usb[1]-usb[0];  h = usb[3]-usb[2];
  translate([-w/2-2, 0, 0]) cube([w+4, h+2, 2]);
  difference() {
    translate([-w/2+.25, .25, 0]) cube([w-.5, h-.5, 2+wall]);
    translate([-w/2+2.25, 2.25, 2]) cube([w-4.5, h-4.5, 10]);
  }
  for (s=[-1,1]) translate([s*(w/2-.25), h/2, 2+wall-1]) scale([.35,6,1]) sphere(r=1, $fn=24);
}

// the four pieces of the top, and how each lies on the printer's bed
cut = kb + .2;                                 // the bend joint, just off the crease so neither piece ends in a sliver
module piece(left, deck) intersection() {
  shell();
  box(left ? -1 : seam, left ? seam : W+1, deck ? -1 : cut, deck ? cut : D+1, -1, Hb+1);
}
module deck_bed()  translate([0, D, Hb]) rotate([180,0,0]) children();                      // deck face down
module slope_bed() translate([0, 0, Hb*cos(a) - (D-kb)*sin(a)]) rotate([180-a,0,0]) children(); // slope face down
module bhalf(l) intersection() { base_plate(); translate([l ? -1 : base_seam, -1, -1]) cube([l ? base_seam+1 : W, D+2, 30]); }

if (part=="deck_left")   deck_bed() piece(true, true);
if (part=="deck_right")  translate([-seam,0,0]) deck_bed() piece(false, true);
if (part=="slope_left")  slope_bed() piece(true, false);
if (part=="slope_right") translate([-seam,0,0]) slope_bed() piece(false, false);
if (part=="base_left")   bhalf(true);
if (part=="base_right")  translate([-base_seam,0,0]) bhalf(false);
if (part=="screen_bar")  screen_bar();
if (part=="usb_door")    usb_door();
if (part=="shell")       shell();
if (part=="base")        base_plate();
module bars() for (x=bar_x) at(x, bar_yb[0], bar_z-4) mirror([0,1,0]) screen_bar();
if (part=="assembly") { color("#46525d") shell(); color("#8a949c") base_plate(); color("#c4521f") bars(); }
if (part=="exploded") {
  color("#4f6475") translate([-14, 22, 26]) piece(true, true);
  color("#6f8aa0") translate([ 14, 22, 26]) piece(false, true);
  color("#6f8aa0") translate([-14, -16, 14]) piece(true, false);
  color("#4f6475") translate([ 14, -16, 14]) piece(false, false);
  color("#c9c2b4") translate([0, 0, -22]) base_plate();
  color("#c4521f") translate([-14, 22, 4]) bars();
}
// stand-ins for the real parts, used to check that everything clears
if (part=="parts") {
  for (x=sx, s=[s0, s0+rows]) on_slope(x, s, -lid-switch_depth) cylinder(d=18, h=switch_depth-.1);     // footswitches
  on_slope(sx[0], s0, -lid) translate([0,0,lid]) cylinder(d=17, h=2.5, $fn=6);                        // a nut on top
  at(scx, g0+glass[1]/2, zl-.75) cube([glass[0], glass[1], 1.4], center=true);                        // glass
  at(scx, g0+glass[1]/2, zl-1.5-4) cube([board[0], board[1], 7.9], center=true);                     // LCD and board
  at(scx + (screen_turned ? -30 : -33), screen_turned ? g0+glass[1]/2-board[1]/2+16 : g0+glass[1]/2+board[1]/2, zl-pcb_back-8)
    cube([63, 16, 7.9]);                                                                              // screw terminals
  box(tx0, tx0+tonex[0], tyc-tonex[1]/2, tyc+tonex[1]/2, base+tl+.05, zl-tonex_gap-.05);              // ToneX body
  at(tx0+33, tyc, zl-tonex_gap) cylinder(d=19, h=15);  at(tx0+76, tyc, zl-tonex_gap) cylinder(d=12, h=18);
  box(tx0+tonex_out-10, tx0+tonex_out+10, tyc+tonex[1]/2+.1, tyc+tonex[1]/2+14.5, base+tl+6, base+tl+28);   // output plug, front
  box(tx0+tonex_in-10, tx0+tonex_in+10, tyc-tonex[1]/2-14.5, tyc-tonex[1]/2-.1, base+tl+6, base+tl+28);     // input plug, back
  for (p=[[66,23,30],[118,23,30],[140,18,28],[14,14,24],[36,12,22]]) at(p[0], wall+.1, low_z) rotate([90,0,0]) cylinder(d=p[1], h=p[2]);
  for (c=[[52,138],[74,138]]) at(c[0]-7.5, c[1]-7.5, base+.1) translate([0,-15,0]) cube([15, 15, 12]);   // NTE10/3
  box(123, 157, 117, 147, base+.1, base+8);                                                           // switch input board
  at(wall+.1, mon_yb, mon_z) rotate([0,90,0]) cylinder(d=16, h=4);                                    // grommet
}
