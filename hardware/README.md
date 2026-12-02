# Rubber-duck enclosure

A parametric OpenSCAD enclosure for an ESP32-CAM stacked on an ESP32-CAM-MB (USB) board.
The stack stands upright with the lens as the duck's eye and USB at the bottom, on a stand
that leans it back by 10 degrees.

**Status: first draft.** It renders cleanly and the parts do not collide in the model, but nothing has been
printed yet. Every board dimension is an estimate until you measure your own boards.

![Front view](preview/front.png) ![Back view](preview/back.png)

To look at it yourself, open `cyberducky_duck.scad` in OpenSCAD and press F5 to preview. Drag to rotate.
Set `view_rot` (degrees) to spin the assembly view.

## Files

| File | What it is |
|---|---|
| `cyberducky_duck.scad` | Source. Edit the values under `MEASURE`, then export. |
| `stl/front.stl` | Front shell: lens window, wings, beak recess, screw posts |
| `stl/back.stl` | Back shell: USB opening, vents, screw holes |
| `stl/stand.stl` | Tilt stand with a USB cable channel |
| `stl/beak.stl` | Beak: glue into the recess in the front shell (print in orange) |

The STL files are generated from the `.scad`. Regenerate them after changing a value:

```sh
openscad -D 'part="front"' -o stl/front.stl cyberducky_duck.scad   # also back, stand, beak
```

Use `part="assembly"` to see all the parts together.

## Before you print

1. Measure with calipers: board width, stack length, stack thickness (lens tip to the back of the MB board),
   the lens centre from the top edge, and the USB plug. Put the numbers in the `MEASURE` section.
2. Check the `ECHO` line OpenSCAD prints for the screw length. Expect 2 x M2 self-tapping screws, about 25 mm.
3. Print the front shell first as a fit test. It is the smallest part that tests the board width, lens position and beak recess.

## Print settings

- Material: PLA to test, PETG or ASA for a warm or sunny spot.
- Layer height 0.2 mm, 3 walls, 15-20% infill, no supports.
- Front and back shells: outer face down on the bed. Stand: base down. Beak: flat side down.
- If the boards fit too tightly or loosely, change `clear` by 0.1 mm at a time. If the shells do not close,
  change `tol`.

## Assembly

1. Press the camera board onto the MB board, with the lens through the front window.
2. Put the beak into its recess with a drop of glue.
3. Close the back shell over the front shell and fasten with the two screws.
4. Plug in USB, feed the cable through the bottom slot and along the stand's channel.

## Known limits

- Board and connector positions are estimates. The USB opening may need moving once you measure.
- Nothing holds the boards in place besides the 0.4 mm gap. If they rattle, add a small piece of foam.
- The vents are only a few slots. If the camera runs warm, make them bigger.
- The Wi-Fi antenna is the PCB trace on the board. It is inside plastic, which is fine, but keep metal away from it.
