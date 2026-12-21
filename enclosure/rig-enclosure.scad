// ToneX rig enclosure: 8 footswitches, Waveshare ESP32-S3-Touch-LCD-4.3B, upright ToneX One,
// two DI transformers, XLR outputs. All sizes in mm.
//
// x = from the left side, yb = from the BACK edge (as on the layout page), z = up from the floor.
// Render one part:  openscad -D part="\"shell_left\"" -o shell_left.stl rig-enclosure.scad

part = "assembly";   // shell_left, shell_right, base_left, base_right, screen_bar, usb_door, ma400_tray, template, assembly

/* [Measure these on the real parts before printing] */
switch_hole   = 12.5;    // footswitch thread 12 mm
switch_depth  = 24;      // below the panel, wires included (measured)
switch_up     = 15;      // how far they stick out above the panel (your preference)
tonex_w       = 40;      // body without jacks. Measured 37 on the face, 40 in two shop listings: check at the base
tonex_d       = 94;      // measured 92, listed 94
tonex_h       = 33;      // body, measured. Above it: footswitch 18, big knob 15, small knobs 11
tonex_window  = 94;      // how much of its length shows, from the knob end. Its body top is 11 mm below the top surface
tonex_out     = 38;      // knob end to the output jack (left), from a photo
tonex_in      = 60;      // knob end to the input jack (right), from a photo
jack_hole     = 9.7;     // guitar input, 3/8" thread
dc_hole       = 8.2;     // 9 V socket: Switchcraft 721A, 5/16"-32 thread, panels up to 3.2 mm
lift_hole     = 6.4;     // ground lift toggle
pedal_hole    = 8;       // wires to the expression pedals
xlr_hole      = 24;      // D-size socket
xlr_screws    = [19, 24];
trafo_d       = 28.7;    // Jensen JT-DB-E
insert_hole   = 4.0;     // M3 heat-set insert. 2.8 to drive screws straight into the plastic

/* [In-ear mixer: Behringer MA400, measured. It sits on a tray bolted to the left end] */
ma          = [104, 58, 33];   // length (left to right), depth, height. Knobs 15 above that
ma_lift     = 4;       // Dual Lock or Velcro under it
ma_yb       = 45;      // its back face from the back edge: centred, so plugs front and back are sheltered
fw          = 5;       // tray flange against the box
tray_bolts  = [30, 124];  tray_bolt_z = 20;    // M3 countersunk into inserts in the left wall
mon_yb      = 17;  mon_z = 14;  mon_hole = 12.2;   // grommet for the monitor cable, left wall: Essentra 498094 (12 mm hole, 3 mm panel)

/* [Box] */
pitch   = 80;            // switch to switch
edge    = 20;            // outer switches to the side
row     = 17;            // rows to the back / front edge
D       = 148.5;         // same as the Vexpress
H       = 47;            // 40 is the lowest: the XLR flanges (31 mm) need about 36
wall    = 3;
lid     = 4;
base    = 3;
r       = 6;
seam    = 163;           // where the shell halves meet
base_seam = 110;         // elsewhere, so the base ties the halves together

/* [Screen: from Waveshare's drawing] */
glass   = [112.4, 75.1];
view    = [95.54, 54.36];
view_top = 8.43;         // glass edge to picture, at the back
pcb_hole_x = 92;  pcb_hole_y = 50;
pcb_hole_top = 6.9;      // glass edge to the first holes (scaled off the drawing)
pcb_back = 9.7;          // glass face to the back of the board

W   = 2*edge + 3*pitch;
sx  = [for (i=[0:3]) edge + i*pitch];
scx = sx[1];  gy = (D - glass[1])/2;                 // glass: centre x, back edge
tx  = (sx[2] + sx[3])/2;  ty = 33;                      // ToneX: centre x, knob end. Centred would be 27; the input jack behind it needs 30
zl  = H - lid;                                        // underside of the lid
bar_x = [scx - pcb_hole_x/2, scx + pcb_hole_x/2];
bar_y = [gy - 6, gy + glass[1] + 6];
bar_z = zl - pcb_back - 6;                            // top of the bars
xlr_x = [71, 128]; xlr_z = 23.5;
dc_x = 199; jack_x = 228; lift_x = 36; low_z = 23.5;
usb_w = 50; usb_h = 36;
rings = [[26.5, 52], [26.5, 96]];
posts = [[7,7],[7,D-7],[7,74],[60,D-7],[49,7],
         [149,7], [148,D-7], [176,50],[254,60],[W-7,7],[W-7,D-7]];
tw  = fw + .5 + ma[0] + .5 + 2.5;                    // tray width
fl = 5; fd = 14;                                      // joint flange: thickness, depth
$fn = 48; e = 0.01;

module at(x, yb, z=0) translate([x, D-yb, z]) children();
module outline(o=0) offset(r=r+o) offset(delta=-r) square([W, D]);
module side(x0, x1) translate([x0, -50, -50]) cube([x1-x0, D+100, H+100]);
module bevel(w, h, t, b) hull() {                     // hole, wider at the top by b on each side
  translate([-w/2, -h/2, -e]) cube([w, h, e]);
  translate([-w/2, -h/2, t-b]) cube([w, h, e]);
  translate([-w/2-b, -h/2-b, t]) cube([w+2*b, h+2*b, e]);
}
module slot_back(x, z, d) at(x, -1, z) rotate([90,0,0]) cylinder(d=d, h=wall+2);

module shell_solid() {
  difference() {
    translate([0,0,base]) linear_extrude(H-base) outline();
    translate([0,0,base-1]) linear_extrude(zl-base+1) offset(r=r-wall) offset(delta=-r) square([W,D]);
  }
  intersection() {
    translate([0,0,base]) linear_extrude(H-base) outline();
    union() {
      for (p=posts) at(p[0], p[1], base) cylinder(d=9, h=zl-base+e);
      // joint flanges: under the lid and down both walls
      translate([seam-fl, 0, zl-fd]) cube([2*fl, D, fd+e]);
      for (y=[0, D-wall-fd]) translate([seam-fl, y, base]) cube([2*fl, wall+fd, zl-base+e]);
      for (y=tray_bolts) at(wall-e, y, tray_bolt_z) rotate([0,90,0]) cylinder(d=9, h=8);   // for the tray
    }
  }
  // screen: locating rim and bosses for the bars
  difference() {
    at(scx, gy+glass[1]/2, zl-3) translate([-glass[0]/2-2, -glass[1]/2-2, 0]) cube([glass[0]+4-.2, glass[1]+4, 3+e]);
    at(scx, gy+glass[1]/2, zl-4) translate([-glass[0]/2-.4, -glass[1]/2-.4, 0]) cube([glass[0]+.8, glass[1]+.8, 5]);
    for (a=[0,90]) at(scx, gy+glass[1]/2, zl-4) rotate(a) translate([-25,-100,0]) cube([50,200,4]);
  }
  for (x=bar_x, y=bar_y) at(x, y, bar_z) cylinder(d=9, h=zl-bar_z+e);
}

module shell() difference() {
  shell_solid();
  for (x=sx, y=[row, D-row]) at(x, y, zl-1) cylinder(d=switch_hole, h=lid+2);
  at(scx, gy + view_top + view[1]/2, zl) bevel(view[0]+2, view[1]+2, lid, 3);
  at(tx, ty + tonex_window/2, zl) bevel(tonex_w+2, tonex_window+1, lid, 2);
  for (p=posts) at(p[0], p[1], base-e) cylinder(d=insert_hole, h=14);
  for (x=bar_x, y=bar_y) at(x, y, bar_z-e) cylinder(d=insert_hole, h=9);
  // back
  for (x=xlr_x) { slot_back(x, xlr_z, xlr_hole);
    for (s=[-1,1], t=[-1,1]) slot_back(x + s*xlr_screws[0]/2, xlr_z + t*xlr_screws[1]/2, 3.3); }  // both diagonals, use two
  slot_back(dc_x, low_z, dc_hole);
  at(dc_x, 2, low_z) rotate([90,0,0]) cylinder(d=15, h=3);   // wall 2 mm thick here, so the nut gets plenty of thread  slot_back(jack_x, low_z, jack_hole);  slot_back(lift_x, low_z, lift_hole);
  // left side: tray bolts and the monitor cable to the MA400
  for (y=tray_bolts) at(-1, y, tray_bolt_z) rotate([0,90,0]) cylinder(d=insert_hole, h=wall+7);
  at(-1, mon_yb, mon_z) rotate([0,90,0]) cylinder(d=mon_hole, h=wall+2);
  // right side: pedal wires
  at(W-wall-1, 75, 18) rotate([0,90,0]) cylinder(d=pedal_hole, h=wall+2);
  // front: the ToneX's USB end
  at(tx-usb_w/2, D+1, base-1) cube([usb_w, wall+2, usb_h+1]);
  // joint bolts, M3 x 16 with nuts
  for (y=[45,75,105]) at(seam-fl-1, y, zl-9) rotate([0,90,0]) cylinder(d=3.4, h=2*fl+2);
  for (y=[11.5, D-11.5], z=[12, 31]) at(seam-fl-1, y, z) rotate([0,90,0]) cylinder(d=3.4, h=2*fl+2);
}

module base_plate() {
  difference() {
    linear_extrude(base) outline();
    for (p=posts) at(p[0], p[1], -e) { cylinder(d=3.4, h=base+1); cylinder(d1=6.6, d2=3.4, h=1.8); }
    for (i=[-2:2]) at(tx+i*8, ty+tonex_d/2+18, -1) translate([-1.5,0,0]) cube([3,36,base+2]);     // air under the ToneX
    for (i=[-3:3]) at(scx+30+i*8, 90, -1) translate([-1.5,0,0]) cube([3,30,base+2]);               // and the controller
    for (c=rings, s=[-1,1]) at(c[0]+s*18.5, c[1], -1) translate([-1.2,-3,0]) cube([2.4,6,base+2]); // cable ties
  }
  // corners that hold the ToneX
  for (a=[0,1], b=[0,1]) at(tx + (a*2-1)*(tonex_w/2+.6), ty + b*tonex_d + (b*2-1)*.6, base-e)
    scale([a*2-1, b ? -1 : 1, 1]) { translate([-8,0,0]) cube([10,2,8]); translate([0,-8,0]) cube([2,10,8]); }
  // rings for the transformers
  for (c=rings) at(c[0], c[1], base-e) difference() {
    cylinder(d=trafo_d+4, h=6); translate([0,0,-1]) cylinder(d=trafo_d+.8, h=8);
    translate([-30,-3,-1]) cube([60,6,8]);
  }
}

module screen_bar() {        // two of these; pegs go into the board's corner holes
  L = bar_y[1]-bar_y[0];
  difference() {
    union() {
      hull() for (y=[0,L]) translate([0,y,0]) cylinder(d=10, h=4);
      for (i=[0,1]) translate([0, L-(gy+pcb_hole_top+i*pcb_hole_y-bar_y[0]), 0]) {
        cylinder(d=6, h=4+6-.3); cylinder(d=2.3, h=4+6+1.2); }
    }
    for (y=[0,L]) translate([0,y,-1]) cylinder(d=3.4, h=6);
  }
}

module usb_door() {          // pushes into the front opening from outside
  translate([-usb_w/2-2, 0, 0]) cube([usb_w+4, usb_h+2, 2]);
  difference() {
    translate([-usb_w/2+.25, 0.25, 0]) cube([usb_w-.5, usb_h-.5, 2+wall]);
    translate([-usb_w/2+2.25, 2.25, 2]) cube([usb_w-4.5, usb_h-4.5, 10]);
  }
  for (s=[-1,1]) translate([s*(usb_w/2-.25), usb_h/2, 2+wall-1]) scale([.35,6,1]) sphere(r=1, $fn=24);
}

module ma400_tray() {        // sits left of the box, x from -tw to 0
  difference() {
    union() {
      linear_extrude(base) intersection() {
        translate([-tw, 0]) offset(r=r) offset(delta=-r) square([tw+2*r, D]);
        translate([-tw, 0]) square([tw, D]); }
      at(-fw, 134, 0) cube([fw, 107, 30]);                                   // flange, clear of the grommet
      hull() { at(-fw-3, 134, base-e) cube([fw+3, 107, e]); at(-fw, 134, base-e) cube([fw, 107, 3]); }
      at(-tw, ma_yb+ma[1]+2.5, 0) cube([2.5, ma[1]+5, 14]);                  // end stop
      for (x=[-tw+2.5, -fw-.5-8]) {                                          // lips front and back
        at(x, ma_yb-.5, 0) cube([8, 2, base+5]);
        at(x, ma_yb+ma[1]+2.5, 0) cube([8, 2, base+5]); }
    }
    for (y=tray_bolts) at(-fw-1, y, tray_bolt_z) rotate([0,90,0]) cylinder(d=3.4, h=fw+2);
    for (y=tray_bolts) at(-fw-e, y, tray_bolt_z) rotate([0,90,0]) cylinder(d1=6.6, d2=3.4, h=1.8);
  }
}

module half(l) intersection() { shell(); side(l ? -1 : seam, l ? seam : W+1); }
module bhalf(l) intersection() { base_plate(); side(l ? -1 : base_seam, l ? base_seam : W+1); }
module flip(h=H) translate([0,D,h]) rotate([180,0,0]) children();   // top face on the print bed

if (part=="shell_left")  flip() half(true);
if (part=="shell_right") translate([-seam,0,0]) flip() half(false);
if (part=="base_left")   bhalf(true);
if (part=="base_right")  translate([-base_seam,0,0]) bhalf(false);
if (part=="screen_bar")  screen_bar();
if (part=="usb_door")    usb_door();
if (part=="ma400_tray")  translate([tw,0,0]) ma400_tray();
if (part=="tray")        ma400_tray();
if (part=="shell")       shell();
if (part=="base")        base_plate();
if (part=="template")    projection(cut=true) translate([0,0,-H+.01]) shell();
if (part=="assembly") { color("#2a333b") shell(); color("#8a949c") base_plate();
  color("#8a949c") ma400_tray();
  color("#c4521f") for (x=bar_x) at(x, bar_y[1], bar_z-4) screen_bar(); }
// stand-ins for the real parts, used to check that everything clears
if (part=="parts") {
  at(scx, gy+glass[1]/2, zl-.75) cube([glass[0], glass[1], 1.4], center=true);
  at(scx, gy+glass[1]/2+.3, zl-5.5) cube([104, 67, 8], center=true);
  translate([scx-33, D-gy-glass[1], zl-18]) cube([63, 16, 10]);                 // terminals
  for (x=sx, y=[row, D-row]) at(x, y, zl-switch_depth) cylinder(d=18, h=switch_depth-.1);            // footswitches
  at(tx-tonex_w/2, ty+tonex_d, base+.1) cube([tonex_w, tonex_d, tonex_h]);
  at(tx, ty+33, base+tonex_h) cylinder(d=19, h=15);  at(tx, ty+76, base+tonex_h) cylinder(d=17, h=18);
  for (k=[[-11,14],[0,10],[11,14]]) at(tx+k[0], ty+k[1], base+tonex_h) cylinder(d=7, h=11);
  at(tx-tonex_w/2-14.5, ty+tonex_out, base+6) cylinder(d=20, h=22);              // flat right-angle plugs
  at(tx+tonex_w/2+14.5, ty+tonex_in, base+6) cylinder(d=20, h=22);
  for (c=rings) at(c[0], c[1], base+.1) cylinder(d=trafo_d, h=21.4);
  for (x=xlr_x) at(x, wall+.1, xlr_z) rotate([90,0,0]) cylinder(d=23, h=30);
  at(jack_x, wall+.1, low_z) rotate([90,0,0]) cylinder(d=18, h=28);
  at(dc_x, wall+.1, low_z) rotate([90,0,0]) cylinder(d=14, h=24);
  at(lift_x, wall+.1, low_z) rotate([90,0,0]) cylinder(d=12, h=22);
  at(-fw-.5-ma[0], ma_yb+ma[1], base+ma_lift) cube(ma);                         // MA400
  at(-fw-.5-11-9, ma_yb, base+ma_lift+16.5-9) cube([18, 15, 18]);               // flat plug, Monitor Input
  at(-fw-.5-ma[0]+25-9, ma_yb+ma[1]+16, base+ma_lift+15-9) cube([18, 15, 18]);  // right-angle plug, phones
  at(-12, mon_yb, mon_z) rotate([0,90,0]) cylinder(d=6, h=11.9);               // monitor cable to the grommet
  at(-1.6, mon_yb, mon_z) rotate([0,90,0]) cylinder(d=16, h=1.5);              // grommet flange outside
}
