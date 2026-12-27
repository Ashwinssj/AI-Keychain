# AI Keychain case

The case that looks like your picture: black armoured body, gold crown with horns, gold button rings, green side strips,
and the "timeline tree" on the back. The look comes from your picture. The sizes come from your real parts.

It has **not been printed yet**. Print the black front and the three button caps first, and check the fit before you print the rest.

![The case](out/look_front_angle.png)

- Case: 58.2 wide x 65.2 long x 21.6 thick (mm)
- With the horns: 81.0 long. Thickest point, over the gold: 26.1.
- The two black halves click together. No screws.
- Three loose square caps sit on your round buttons, so they look like the square keys in your picture.
- The gold and green parts are glued on.

## The print files

Everything is in `out/print/`. A copy is in **Documents / ai_keychain_case / print**.

| File | Colour | What it is |
|---|---|---|
| `1_front_black.stl` | black | Front half. **Print this one first.** |
| `2_back_black.stl` | black | Back half, with the tree cut into it |
| `3_gold_parts.stl` | gold | Crown with horns, three button rings, two side brackets |
| `4_green_strips.stl` | bright green | Two small strips |
| `5_button_caps_black.stl` | black | The three square button caps. **Print them together with file 1** |
| `colour_printer/` | | Only for printers that can print several colours. See below |

![The print files](out/look_print_parts.png)

From left to right: files 1, 2, 3, 4 and 5, as they lie on the printer. Every file already lies the right way up. Do not turn
anything. **No supports are needed.**

### If your printer prints one colour at a time

Print the five files, each in its own colour. The "Talk Save Next" words and the tree are shallow grooves. Fill them with a
gold and a green paint pen (a fine one, about 0.7 mm) and wipe the extra off before it dries. The picture
[out/look_back.png](out/look_back.png) shows which line is gold and which is green. Keep paint out of the round grille, the slot
around the BOOT flap and the small holes.

### If your printer can print several colours

Use the two files in `colour_printer/` instead of files 1 and 2. **Use the same plastic for every colour in these two files:**
black, gold and green PETG. PETG and PLA do not stick to each other, so the words and the tree would fall out.

- `front_black_gold.3mf` : black front with gold words
- `back_black_gold_green.3mf` : black back with the gold and green tree

Each file is **one object made of several parts**. If your slicer asks, keep the parts together. The colours are stored in the
file, but some slicers ignore them. Then click each part in the object list and pick its colour yourself: the names start with
`gold_` or `green_`, and the rest is black.
If the slicer lists the parts as separate objects, select them all and choose "Merge". Do not use "Arrange": it would pull them apart.
The three `.stl` files in that folder are the coloured pieces alone. You need them only if your slicer cannot open 3MF files.

You still print files 3, 4 and 5.

## Print settings

| Setting | Use |
|---|---|
| Supports | None |
| Nozzle | 0.4 mm |
| Layer height | 0.2 mm. For the gold parts (file 3) use 0.1 mm, so the V and the horns come out smooth. 0.12 is fine too |
| Walls | 2 for all black parts (files 1, 2 and 5, and the two colour files). 3 for the gold and green parts (files 3 and 4) |
| Infill | 20 % |
| Black parts (files 1, 2 and 5) | PETG. The BOOT flap on the back has to bend. PLA may crack there |
| Gold and green parts (files 3 and 4) | PLA is fine. "Silk gold" looks best |
| First-layer squash ("elephant foot") correction | 0.1 mm, not more. In Cura it is called "Initial Layer Horizontal Expansion": enter -0.1 |
| Brim | 3 mm for the gold parts (file 3), because the two side brackets stand on a thin edge. Not needed for the others |

## Check the fit first

1. Print `1_front_black.stl` and `5_button_caps_black.stl`.
2. Put a cap on each of the three buttons: the wide rim down, the long side across the board.
3. Lay the front on the board. The three caps must come up through their holes and click when you press them. The picture must sit
   inside the window.
4. If that is right, print the rest. If not, tell Claude which way it is off.
5. When all files are printed, try everything once **without glue**. Do steps 1 and 2 below. Then lay the crown, the three rings, the
   two brackets and the two strips into their places on the front (step 5 says which side is up). Each must drop in. If one is tight,
   sand its edge a little. Take them off again and do steps 7 to 16. Plug in the USB cable. The buttons, BOOT, the cable and all four
   clips must work.
6. Then open the case, take the board out and go on with step 3. This test comes first because, once the gold and green parts are glued
   on, a new front (file 1) also needs new files 3 and 4.

## Putting it together

![How the parts go together](out/look_exploded.png)

**You also need:** a pin, a small flat screwdriver or a coin, super glue, fine sandpaper or a small file, small scissors, a toothpick,
sticky tape, double-sided tape, a piece of soft foam tape about 2 mm thick, and a split ring of 20 to 25 mm. If you print in one
colour, also a gold and a green paint pen.

**Gold and green first, electronics last.**

1. Clear the small holes with a pin. In the round grille only the 7 holes in the middle go through. The others are meant to be closed.
   The slot around the BOOT flap must be open on three sides. The fourth side, between the two round holes, is the hinge: do not cut it.
   Then look into the back half from the open side. Behind the left and right walls there are four long narrow slots, two on each side.
   Slide a strip cut from a playing card down each one. It must go in about 12 mm deep: the clips bend into these slots. Do the same in
   the two short cuts near the screen end, and in the small gap behind the post on the right side.
2. Click the two empty black halves together once, and open them again. There is a small slot on the button end: push a coin or a
   flat screwdriver all the way in and twist. It needs some force.
3. Lay the gold crown into its place on the front without glue once more. It should drop in.
4. Glue it with a few small drops of super glue. Keep glue away from the window and the button holes.
5. Glue the three gold rings, then the two side brackets, then the two green strips into the grooves beside the brackets.
   Turn the rings and the brackets over first: the side that lay on the print bed is the side you will see. A ring has a small step on
   the inside. That side goes down into the groove, and its four small gaps fit over the four small bridges there. The crown and the
   strips are not turned over. Left and right brackets are the same. So are the two strips.
   **Let the glue dry for at least an hour.**
6. If you print in one colour: paint the words and the tree now, and let it dry.

**Then the electronics. Take care with the battery. Never press it, bend it or poke it.**

7. Pull out the USB cable and switch the device off (hold BOOT for 2 seconds). Two thin blue wires run past the BOOT button, and one of
   them lies on the edge of the white tape. With a toothpick, push both a little away from the button and off the edge of the tape.
8. Lift the edge of the white tape beside BOOT. Thin wires run under it too. Cut off only the tape that reaches past the metal cover,
   with small scissors, not a knife. Then tape the two blue wires down, one on each side of the button. The push pin comes down between
   them.
9. Press the thin copper wires on the microphone's printed face flat.
10. Cut a ring from the foam tape: hole about 4.4 mm, outside about 8 mm. Stick it around the microphone hole. Do not cover the sound
    hole.
11. Lead the black antenna cable and the green wire around the sound tube in the case, not under it.
12. Lower the board into the back half. It must lie flat on all the little posts around the edge. The foam ring may hold it up a
    little: press the board down gently at its edges.
13. Test BOOT now, before closing. Hold the board down with one finger on the front, beside the screen. With the other hand press the
    end of the flap from outside, where the three lines are. It should move about 1 mm and click.
    - No click: take the board out, put a small drop of glue on the pin tip and let it dry completely, best overnight, before the
      board goes back in. Wet glue would stick the pin to the BOOT button.
    - Always pressed: take the board out and file the pin tip shorter.
14. Put the three square caps on the buttons: the wide rim down, the long side across the case, as straight as you can. A tiny piece of
    double-sided tape on a button keeps its cap straight and stops it from rattling.
15. Lower the front straight down. The three caps must come up through their holes. If one does not, nudge it with a toothpick from
    outside.
16. Press the two halves together, first at both sides near the buttons, then at both sides near the screen: four clicks.
    Do not force it. If it does not close, something is too tall. Open it and look.

A 30 mm split ring can touch the horns. 20 to 25 mm swings free.

When you open the case again, the three caps are loose. Do not lose them.

## What is on the back

- **BOOT**: press the end of the flap, where the three lines are.
  - Short tap: screen off
  - Hold 2 seconds: device off
  - Hold 1 second when it is off: device on
- **RESET**: the small hole below the flap. Push a paper clip straight in, gently.
- The hole near the USB side shows the charging light. **Do not push anything into it.**
- The round grille is over the microphone. **Do not push anything into it.**

## Where it is different from your picture, and why

| In the picture | On the real case | Why |
|---|---|---|
| Square keys | Square keys too, but they are loose caps, and a little smaller | Your real buttons are round. The caps sit on them |
| Thin letters | Thicker letters | Thin ones would not print |
| Grille at the top left of the back | A little lower | It sits over your real microphone |
| Plain back | A flap and two small holes in the tree | BOOT, RESET and the charging light |
| Side brackets near the middle | A little higher | The USB opening is behind the left one |
| Glowing green strips | Bright green plastic | There is no light behind them. "Glow" filament glows in the dark |
| Screws in the corners | Round marks that look like screws | The case clicks together |
| 36 x 36 mm case | 58 x 65 mm | Your board is 50 x 57 mm |

## How to look at it in SolidCraft

1. Open the SolidCraft app.
2. Choose **File > Open**.
3. Go to **Documents / ai_keychain_case / case.sc**.

If the file is already open, close it and open it again. Press **Home** to see the front like in your picture. There are also
two saved views, "Case front" and "Case back".

Your real parts are inside as simple stand-ins. You can hide any part. A stand-in for the USB plug (`hw_usb_plug`) is there too,
already hidden.

## What is in this folder

| File | What it is |
|---|---|
| `out/look_*.png` | Pictures of the finished case |
| `out/compare_front.png`, `compare_back.png` | Your picture beside the model |
| `out/print/` | The print files |
| `out/case.sc` | The design for SolidCraft |
| `out/case.step` | The case for other CAD programs. `case_with_hardware.step` also has the stand-in parts |
| `out/report.txt` | All sizes and gaps |
| `params.json` | All the numbers |
| `build_case.py` | The program that makes everything |
| `style_*.py`, `studio.py` | Parts of that program: outlines, gold parts, back art, pictures |
| `hardware_spec.json` | Where every size comes from |
| `sc`, `SOLIDCRAFT_NOTES.md` | Helpers for that program |
| `reference/` | Your photos and your picture |
| `work/` | Test scripts and scratch files. You can ignore it |

## Only if something does not fit

You do not need to measure anything before printing. The case has spare room where I was not sure. If something is off, the easiest
way is to tell Claude which line of this table it is. Or do it yourself: write the text from the middle column after `--set`:

```
python3 /home/karan/ardino/hardware/case/build_case.py --set case.cap_gap=0.5
```

This changes the number in `params.json` and makes all files again. It takes about 5 minutes. If a number cannot work, it says why and
changes nothing. `=` sets a number, `+=` makes it larger, `-=` makes it smaller. All numbers are in mm.

| Problem | Write this after `--set` | Print again |
|---|---|---|
| The two halves are too tight | First check that the four long slots are free (step 1). If they are: `case.lip_gap=0.25` | 1 |
| The case comes open too easily | `case.snap_h=0.6` | 1 |
| The case does not close fully | `case.hold_gap=0.4` | 1 |
| A gold or green part does not go into its place | First sand its edge a little. If that is not enough: `style.gap=0.25` | 1, 3 and 4 |
| A button cap rubs in its hole | `case.cap_gap=0.5` | 5 |
| A button stays pressed | `btn.z_tip+=0.5` | 5 |
| The caps stand out too far | `btn.z_tip+=0.5 --set case.cap_top_t=0.6`. This makes them 0.4 lower | 5 |
| A cap must be pushed in too deep before it clicks | `btn.z_tip-=0.5` | 5 |
| BOOT stays pressed | `boot.d_top+=0.3` | 2 |
| BOOT needs a hard, deep press | `boot.d_top-=0.3` | 2 |
| The microphone is pressed by the round tube | `mic.d_face+=0.5` | 2 |
| The USB cable hits the edge of its opening, up or down the case | `usb.yc+=0.5` moves the opening toward the keyring, `usb.yc-=0.5` toward the buttons | 1 and 2. For `+=` also 3 and 4 |
| The USB cable hits the front or back edge of its opening | `usb.dc+=0.3` moves the opening toward the back, `usb.dc-=0.3` toward the front | 1 and 2 |
| The picture is off to one side of the window | `oled.lit_xc+=0.5` moves the window to the right, `oled.lit_xc-=0.5` to the left | 1 and 3 |
| The picture is too high or too low in the window | `oled.lit_yc+=0.5` moves the window toward the keyring, `oled.lit_yc-=0.5` toward the buttons | 1 and 3 |
| A button hole is off to one side | `btn.left_x+=0.2` moves the left hole to the right, `-=` to the left. The others are `btn.mid_x` and `btn.right_x`. If all three are off, change all three by the same amount | 1. If you move only one, more than 0.2 toward the next one, also 3 and 5 |
| A button hole is too high or too low | `btn.left_y+=0.3` moves the left hole toward the screen, `-=` away from it. The others are `btn.mid_y` and `btn.right_y`. Not more than 0.3 down, the words need the room | 1 |
| The back is pushed out by the long pins | `xiao.pin_tip_d+=0.5`. This makes the case thicker | 2 |

If the gold and green parts are already glued on, a new file 1 also needs new files 3 and 4.
"Right" is seen from the front, with the buttons at the bottom. "Print again" gives the file numbers. With a colour printer,
`front_black_gold.3mf` stands for file 1 and `back_black_gold_green.3mf` for file 2.

## Parts and the sizes used

| Part | Size used (mm) | Source |
|---|---|---|
| Perforated board | 57 x 50 x 1.6, holes 2.54 apart | Your measurement; thickness from the photos; [board type](https://techiesms.com/product/2x3-inch-zero-pcb-board/) |
| Seeed Studio XIAO ESP32C3 | 21.0 x 17.8 x 1.2 | [Product page](https://www.seeedstudio.com/Seeed-XIAO-ESP32C3-p-5431.html), [drawing](https://files.seeedstudio.com/wiki/XIAO/Seeed-Studio-XIAO-Series-Package-and-PCB-Design.pdf) |
| USB-C socket on it | 8.94 x 3.26 x 7.35 | [Socket data](https://lcsc.com/product-detail/C165948.html) |
| BOOT / RESET buttons on it | 3.0 x 2.5, about 1.5 high | [Similar button](https://lcsc.com/product-detail/Tactile-Switches_DEALON-TD-1183SN-1-5H-250_C2905193.html) |
| 1.3 inch screen (SH1106) | Board 35.4 x 33.5 x 1.2, glass 34.5 x 23.0, lit area 29.42 x 14.7 | [Shop page](https://techiesms.com/product/1-3-inch-oled-display-i2c-sh1106-white/), [datasheet](https://cdn.shopify.com/s/files/1/0264/7629/files/DM-OLED13-637_Datasheet.pdf) |
| INMP441 round microphone board | 14.0 across | [Drawing](https://techiesms.com/wp-content/uploads/2023/07/INMP441-MEMS-High-Precision-Omnidirectional-Microphone-Module-I2S-1.jpg), [chip datasheet](https://microcontroller-course.web.cern.ch/Project_Material/resources/INMP441.pdf) |
| LiPo battery | About 35 x 20 x 4.0 | Your measurement (4 thick, 20 wide); length from the photos; [similar cell](https://www.lipoly-battery.com/wp-content/uploads/2019/05/LP502035_3.7V_300mAh.pdf) |
| Antenna and cable | 0.2 thick, cable 1.13 | [Datasheet](https://files.seeedstudio.com/318020748/Res/318020748_M01-0601770R0A_Datasheet.pdf) |
| Three push buttons, 6 x 6 x 8 | Body 6 x 6 x 3.5, round plunger 3.5, its tip 8.8 above the board | Height of the tip from the photos; [shop page](https://techiesms.com/product/tactile-pushbutton-switch-6x6x8mm-pack/), [drawing](https://techiesms.com/wp-content/uploads/2026/06/Push-Button-2D-model.png) |
| USB-C cable plug | 12.35 x 6.5 (typical largest size) | From memory of the USB rules. The opening is 14 x 8, so normal plugs fit |

More links are at the end of `hardware_spec.json`, under `sources`.
