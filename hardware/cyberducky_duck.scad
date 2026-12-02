/*
 * CyberDucky Vision - rubber-duck enclosure for an ESP32-CAM stacked on an ESP32-CAM-MB (USB) board.
 *
 * The stack stands upright: camera facing forward (the "eye"), USB at the bottom.
 * Four printable parts: front shell, back shell, tilt stand, beak (print the beak in orange).
 *
 * Usage: set `part` below, or export one part at a time from the command line:
 *   openscad -D 'part="front"' -o front.stl cyberducky_duck.scad
 *
 * All values marked MEASURE are estimates. Check them with calipers before printing.
 */

$fn = 72;

part = "assembly";   // "assembly", "front", "back", "stand", "beak"
view_rot = 0;           // spin the assembly view around the vertical axis (degrees)

// ---- MEASURE: your electronics (mm) ----
board_w        = 27.0;  // ESP32-CAM / MB board width
stack_l        = 46.0;  // length of the stacked boards, camera end to USB end
stack_d        = 26.0;  // thickness of the stack from lens tip to the back of the MB board
lens_from_top  = 8.0;   // centre of the lens, measured down from the top end of the board
lens_hole_d    = 11.0;  // hole in the front wall for the lens barrel
usb_w          = 14.0;  // opening for the USB plug (width)
usb_len        = 10.0;  // opening for the USB plug (along the depth)
usb_from_back  = 4.0;   // centre of the USB connector, measured from the back of the MB board

// ---- Print and style settings ----
wall       = 2.4;   // outer wall
clear      = 0.4;   // gap around the boards
front_cav  = 12.0;  // cavity depth in the front shell (lens module + camera PCB)
rb         = 3.0;   // corner radius of the lower body
head_squash = 0.7;  // 1 = round head, lower = flatter head
tilt       = 10;    // degrees the stand leans the duck back
tol        = 0.15;  // gap between mating printed parts
lip_h      = 3.0;   // depth of the joint between the shells
post_x     = 8.0;   // screw post spacing from the centre line
post_depth = 8.0;   // depth of the screw hole in the front post
beak_w     = 16.0;
beak_h     = 7.0;

// ---- Derived values ----
cav_w      = board_w + 2 * clear;
cav_d      = stack_d + 2 * clear;
outer_w    = cav_w + 2 * wall;
back_cav   = cav_d - front_cav;
front_total = wall + front_cav;
back_main  = wall + back_cav;
D          = front_total + back_main;           // total body depth
z_o_bot    = -clear - wall;                      // z = 0 is the bottom of the board stack
z_c        = stack_l + clear;                    // centre of the head dome
lens_z     = stack_l - lens_from_top;
beak_z     = lens_z - 13;
post_z     = z_c + 3;
screw_len  = back_main + post_depth;
// Lowest point of the tilted body bottom, minus the thinnest stand section (4 mm)
stand_zmin = -D * sin(tilt) + z_o_bot * cos(tilt) - 4;

echo(str("Body: ", outer_w, " wide x ", z_c + outer_w / 2 * head_squash - z_o_bot, " tall x ", D, " deep mm"));
echo(str("Screws: 2 x M2 self-tapping, longest standard length that fits = ", floor(screw_len / 5) * 5, " mm (hole allows ", screw_len, " mm)"));

// ---- 2D profiles in (x, z_body) ----
module outer2d() {
    hull() {
        translate([0, z_c]) scale([1, head_squash]) circle(d = outer_w);
        for (s = [-1, 1]) translate([s * (outer_w / 2 - rb), z_o_bot + rb]) circle(r = rb);
    }
}

module cavity2d() {
    intersection() {
        translate([-cav_w / 2, -clear]) square([cav_w, stack_l + 2 * clear + outer_w]);
        offset(r = -wall) outer2d();
    }
}

// ---- Front shell (print with the outer face down) ----
module front() {
    difference() {
        union() {
            difference() {
                union() {
                    linear_extrude(front_total) outer2d();
                    // Wings: long and shallow so they print without support
                    for (s = [-1, 1])
                        translate([s * (outer_w / 2 - 0.3), 18, 6.5])
                            scale([2.2, 9, 6]) sphere(1);
                }
                translate([0, 0, wall]) linear_extrude(front_cav + 1) cavity2d();
                // Rabbet: remove the outer half of the rim so the back shell lip fits
                translate([0, 0, front_total - lip_h])
                    linear_extrude(lip_h + 0.1)
                        difference() {
                            offset(r = 2) outer2d();
                            offset(r = -(wall / 2 + tol)) outer2d();
                        }
            }
            for (s = [-1, 1]) translate([s * post_x, post_z, wall - 0.1])
                cylinder(d = 5.0, h = front_total - wall + 0.1);
        }
        // Lens window and a shallow ring around it
        translate([0, lens_z, -1]) cylinder(d = lens_hole_d, h = wall + 2);
        translate([0, lens_z, -0.01]) difference() {
            cylinder(d = lens_hole_d + 7, h = 0.6);
            translate([0, 0, -1]) cylinder(d = lens_hole_d + 3.5, h = 3);
        }
        // Recess for the beak plate
        translate([-(beak_w + 0.3) / 2, beak_z - (beak_h + 0.3) / 2, -0.01])
            cube([beak_w + 0.3, beak_h + 0.3, 0.9]);
        // Pilot holes for M2 self-tapping screws
        for (s = [-1, 1]) translate([s * post_x, post_z, front_total - post_depth])
            cylinder(d = 1.8, h = post_depth + 1);
    }
}

// ---- Back shell (print with the outer face down) ----
module back() {
    difference() {
        union() {
            difference() {
                linear_extrude(back_main) outer2d();
                translate([0, 0, wall]) linear_extrude(back_main) cavity2d();
            }
            // Lip that slides into the front shell rabbet
            translate([0, 0, back_main])
                linear_extrude(lip_h)
                    difference() {
                        outer2d();
                        offset(r = -wall / 2) outer2d();
                    }
            for (s = [-1, 1]) translate([s * post_x, post_z, wall - 0.1])
                cylinder(d = 5.4, h = back_main - wall + 0.1);
        }
        // Screw holes with a countersink
        for (s = [-1, 1]) translate([s * post_x, post_z, -1]) {
            cylinder(d = 2.4, h = back_main + 2);
            translate([0, 0, 1]) cylinder(d1 = 2.4, d2 = 4.6, h = 1.2);
        }
        // USB plug opening through the bottom wall
        translate([-usb_w / 2, z_o_bot - 1, wall + usb_from_back - usb_len / 2])
            cube([usb_w, wall + 2 * clear + 2, usb_len]);
        // Vent slots on the back face
        for (i = [0 : 3]) translate([-7, 18 + i * 5, -1]) cube([14, 1.6, wall + 2]);
    }
}

// ---- Beak (print flat side down, ideally in orange) ----
module beak() {
    translate([-beak_w / 2, -beak_h / 2, 0]) cube([beak_w, beak_h, 0.8]);
    intersection() {
        union() {
            for (s = [-1, 1]) translate([s * beak_w * 0.2, 0, 0.8])
                scale([beak_w * 0.32, beak_h * 0.45, 4.0]) sphere(1);
        }
        translate([-50, -50, 0.8]) cube([100, 100, 50]);
    }
}

// ---- Tilt stand ----
module footprint(m = 0) {
    translate([0, -D / 2]) offset(r = rb + m) square([outer_w - 2 * rb, D - 2 * rb], center = true);
}

module stand() {
    pocket_d  = 8;
    hole_y = -D + wall + usb_from_back;
    difference() {
        intersection() {
            translate([0, 0, -stand_zmin]) rotate([tilt, 0, 0]) difference() {
                translate([0, 0, z_o_bot - 40])
                    linear_extrude(40 + pocket_d)
                        translate([0, -D / 2 - 3])
                            offset(r = 3) square([outer_w + 12 - 6, D + 22 - 6], center = true);
                translate([0, 0, z_o_bot]) linear_extrude(pocket_d + 1) footprint(0.4);
                translate([-usb_w / 2, hole_y - usb_len / 2, z_o_bot - 60])
                    cube([usb_w, usb_len, 61]);
            }
            translate([-100, -100, 0]) cube([200, 200, 100]);
        }
        // Cable channel from the USB hole to the rear of the stand
        hy = hole_y * cos(tilt) - z_o_bot * sin(tilt);
        translate([-(usb_w / 2), hy - 80, -0.01]) cube([usb_w, 80, 7]);
    }
}

// ---- Output ----
if (part == "front") front();
else if (part == "back") back();
else if (part == "beak") beak();
else if (part == "stand") stand();
else if (part == "assembly") {
    // Assembly view (upright, camera facing +y)
    rotate([0, 0, view_rot]) {
    color("#5b6770") stand();
    translate([0, 0, -stand_zmin]) rotate([tilt, 0, 0]) {
        color("#ffd23f") rotate([90, 0, 0]) front();
        color("#f2c230") translate([0, -D, 0]) rotate([90, 0, 0]) mirror([0, 0, 1]) back();
        color("#ff7a1a") translate([0, -0.8, beak_z]) rotate([-90, 0, 0]) beak();
    }
    }
}
