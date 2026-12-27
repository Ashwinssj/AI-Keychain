# SolidCraft CLI 0.51.2 — enclosure scripting cheat sheet

Everything below was run on this machine (Flatpak `io.tangencylabs.solidcraft`, CLI 0.51.2). Working scripts and their
snapshots are in `/home/karan/ardino/hardware/case/work/api/` (referenced by their prefix: `[01b]` = `01b_*.json`, `[05c]` = `05c_*.json` …; scripts
named `FAIL_*.json` fail on purpose and document an error). A complete two-piece demo case that uses every recipe:
`work/api/example_case.py` → `example_case.json` (102 steps, evaluates in about 3 s).

## 0. The ten rules that save the most time

1. Always absolute paths under `/home/karan/ardino/hardware/` (the sandbox sees nothing else; a relative path gives `No such file or directory`).
2. A script is a JSON array of `{"command": ..., "params": {...}}`. Step numbers in error messages are **1-based**.
3. Sizes and positions (`length`, `corner`, `base`, `distance`, sketch points, plane `origin`, `translate` …) accept numbers (mm) or expression strings (`"L/2 - wall"`, `"1.6 mm"`).
4. **Edge and face picks do NOT accept expressions** — only numeric `[x,y,z]`, `{body,index}`, or (faces only) a face *name*. So build geometry that needs no picks (sketch → extrude, primitives with `operation` + `targets`), and compute the few unavoidable picks in a generator script (Python) from the same numbers that feed the parameters.
5. Always give `targets: ["body"]` on every `cut` / `join`. Without it a cut cuts **every** body it passes through and a join **merges every body it touches into one** `[03g] [04e]`.
6. Always give `body_name` when making a body and `name` when making a feature (needed later by `targets`, `solid.mirror features`, `solid.pattern.rectangular features`, `timeline.suppress`).
7. Rounded outline = `sketch.rectangle.rounded` + `solid.extrude`. Hollowing = a second inset rounded rectangle extruded as a cut (independent floor and wall thickness, 20× faster than `solid.shell`).
8. Let joined pieces overlap the wall by 0.1–0.2 mm, and let cut tools stick out 1 mm on both sides of a wall. A join that touches nothing leaves a floating piece (`kernel.shells` = 2 and a timeline warning).
9. Run with `--param-check strict`: otherwise a misspelt key (`bodyname`) is silently ignored.
10. After every run check: exit code, `bodies[].closed == true`, `bodies[].kernel.shells == 1`, timeline `error`/`warning`, and `inspect.interference` between the shells.

## 1. CLI

```bash
SC=/home/karan/ardino/hardware/case/sc ; D=/home/karan/ardino/hardware/case/work
$SC run $D/case.json --param-check strict --results \
    --out $D/all.stl --out $D/all.step --out $D/all.3mf --save $D/case.sc      # --out = ALL bodies in one file
$SC eval $D/case.json                      # JSON report (bodies, params, sketches, timeline, total); exit 1 if a feature failed
$SC snapshot $D/case.json --out $D/shot.png --width 900 --height 700 --view iso --no-grid
$SC commands lip                           # registry entries whose id contains "lip" (each has a one-paragraph `params` doc)
$SC commands --id plastic.lip              # full doc + input/output JSON schema of one command
$SC exec expr.evaluate '{"expression":"max(3,5)*1 mm"}'     # one command in an empty design
$SC script $D/case.sc                      # design file -> replayable command script ({about, commands:[...]})
```

- `run` without `--results` prints the same measurement report as `eval`; with `--results` it prints a JSON **array**, one reply per step (feature steps: `{feature, name, bodies, created_bodies, changed_bodies, removed_bodies, warning, ms}`; `parameters.add`: `{name, value, unit}`; inspect/export steps: their own reply). `--quiet` prints nothing, `--json-out FILE` writes the JSON to a file, `--timings` adds per-step ms.
- `--param NAME=EXPR` (repeatable) and `--params-file f.json` (`{"L":"70 mm"}`) override `parameters.add` values **before** the script runs; work with `run` and `eval`. Unknown name → `error: run: --param nosuch: no parameter ...`, exit 1. See the pick caveat in section 3.
- `run design.sc`/`eval design.sc`/`snapshot --in design.sc` work on saved designs; `run extra.json --in design.sc --out … --save …` replays extra steps on top of a saved design `[13b]`.
- `eval` executes the whole script **including `file.export_*` steps** (it writes those files) `[13a]`.
- Speed: every primitive/extrude/boolean is 2–50 ms; `solid.shell` ~1 s; fillets 30–700 ms.

## 2. Parameters and expressions

```json
{"command":"parameters.add","params":{"name":"wall","expression":"1.6 mm"}},
{"command":"parameters.add","params":{"name":"nx","expression":"5","unit":""}},
{"command":"parameters.add","params":{"name":"tilt","expression":"30 deg"}},
{"command":"parameters.change","params":{"name":"wall","expression":"2 mm"}},
{"command":"parameters.change","params":{"changes":{"L":"45 mm","H":"20 mm"}}}
```

- Bare JSON numbers are mm. A parameter whose expression has no unit (`"5"`) is still a **length in mm** unless `"unit": ""` is given; then `(nx-1)*pitch` works, otherwise it fails with `cannot subtract a length and an area`.
- Units are checked: `wall * wall` is an area, and mixing it with a length fails (`cannot subtract a length and an area`). A bare number added to a length is taken as mm (`"wall + 2"` = 3.6 mm, `"2*3"` as a height = 6 mm) `[11b]`; the recipes write `"wall + 2 mm"` anyway.
- Functions (from `parameters.complete`): `sin cos tan asin acos atan atan2 sqrt abs min max floor ceil round exp ln log log10 sign hypot pow trunc mod sinh cosh tanh asinh acosh atanh`, constant `pi`, operators `+ - * / ^ %`. Verified: `max(3,5)*1 mm`, `min(2mm,3mm)`, `sin(30 deg)`, `10 mm / 3`, `1 in` (=25.4).
- **No `if()`, no comparisons, no `?:`** (`unexpected '>'`). Function names cannot be parameter names: `floor` is refused (`'floor' is a function name`) — use `flr`.
- Sketches add their own driven parameters (`d1`, `d3` …) — avoid those names.
- Conditional geometry that works:
  - 0/1 switch parameter that parks a cut tool far away (a cut that misses is not an error): `"base": ["L/2 + (1-has_hole)*1000 mm", "W/2", "-1 mm"]` `[11a]`.
  - `{"command":"timeline.suppress","params":{"feature":"hole_b","suppressed":true}}` as a script step (reply `{feature, suppressed}`) `[11a]`.
  - `min()/max()` to clamp, e.g. `"radius": "min(lugw, lugl+1 mm)/2 - 0.05 mm"` `[08a]`.
  - Anything else: decide in the Python generator.
- Zero / negative sizes: `solid.box` with a 0 size → `box needs a positive size in x, y and z`; a **negative** box size is accepted and builds the box on the other side of the corner; `solid.cylinder` diameter ≤ 0 → `radius must be positive`; unknown parameter → `unknown parameter 'Lx'`.

## 3. Picking edges and faces

| what | accepted | not accepted |
|---|---|---|
| edge (`solid.fillet`, `solid.chamfer`) | `[x,y,z]` numbers on the edge, `{"point":[x,y,z]}`, `{"body":"base","index":0}` | expressions (`an edge is a point [x,y,z], {point} or {body, index}`) |
| face (`solid.shell`, `solid.offset_face`) | `[x,y,z]` numbers on the face, `{"point":[x,y,z]}`, or a face **name** such as `"F2:top"` | expressions (`a face is a point [x, y, z] on it, or its name from model.faces`) |
| `plastic.*` `position` / `face` | numbers on a planar face | expressions; a point that is not on a face |

- List what exists (as script steps, read the reply with `--results`): `{"command":"model.faces","params":{"body":"base"}}` → per face `index, name, area, centroid, plane_normal, point, cylinder?`; `{"command":"model.edges","params":{"body":"base"}}` → per edge `index, name, start, mid, end, length`.
- Face names are `F<timeline id of the feature>:<role>`; sketches count in the numbering, so the first sketch is 1 and its extrude is `F2`. For a `sketch.rectangle.rounded` extruded from Z: `F2:top` (far end), `F2:start` (sketch plane), `F2:side:l1` (-Y side), `l2` (+X), `l3` (+Y), `l4` (-X), `F2:side:a1..a4` (corner arcs, starting bottom-left, counter-clockwise). A pocket cut made by feature 4: `F4:start` is the floor, `F4:side:l1..` the inner walls. Named faces survive parameter overrides `[02d]`.
- Give `body` with every pick: without it a point lying on edges of two bodies is refused (`[30, 0, 12] lies on edges of 2 bodies, base and lid: name the one to round with 'body'`) `[FAIL_07i]`.
- A pick is resolved **once, when the step runs**, and stored topologically. Consequences:
  - `parameters.change` steps placed *after* the picks rebuild fine (box 60→80, fillet follows) `[01d]`.
  - `--param L=80` changes the value *before* the picks run, so a numeric pick computed for L=60 may miss: `no edge at [60, 0, 6]: the nearest edge is 6.000 mm away`, or `the reference ... no longer exists as it was picked`. A pick that stays on its edge for the new value still works (the middle of a long straight edge is the safest point).
  - Robust workflow: keep dimensions in a Python dict, emit `parameters.add` from it and compute pick coordinates from the same dict; re-generate instead of using `--param` (`example_case.py`). The saved `.sc` still has live parameters the owner can change in the app.

## 4. Recipes

Shared conventions in the snippets: parameters `L W H R wall flr` exist; the shell body is `base`, occupying X 0..L, Y 0..W, Z 0..H; a horizontal sketch plane at height z is
`{"origin":[0,0,"z-expr"],"x_dir":[1,0,0],"y_dir":[0,1,0]}`.

### 4.1 Rounded-rectangle solid

Robust (no picks, follows any parameter change) `[01b]`:
```json
{"command":"sketch.create","params":{"plane":{"origin":[0,0,0],"x_dir":[1,0,0],"y_dir":[0,1,0]},"name":"sk_outer"}},
{"command":"sketch.rectangle.rounded","params":{"p0":[0,0],"p1":["L","W"],"radius":"R"}},
{"command":"sketch.finish","params":{}},
{"command":"solid.extrude","params":{"sketch":"sk_outer","distance":"H","operation":"new","body_name":"base","name":"base_block"}}
```
- Sketch commands that take expressions in their points: `sketch.rectangle.rounded` (p0, p1, radius), `sketch.rectangle.two_point`, `sketch.circle.center` (center, diameter|radius), and the plane `origin`. `sketch.slot.center_to_center` takes an expression only for `width`; its `p0`/`p1` must be numbers.
- `radius` must be strictly less than half the shorter side (`"uh/2"` is refused; use `"uh/2 - 0.01 mm"`).
- Several closed loops in one sketch: a loop inside another is a hole (ring), so "outer rounded rectangle + inner rounded rectangle" extrudes as a ring and "tab outline + circle" as a tab with a hole. Loops lying side by side are all extruded; with `operation: new` each becomes its own body (`sk`, `sk (2)`) `[11b]`.
- Extrude direction = `x_dir × y_dir` of the plane (`[1,0,0]`,`[0,1,0]` → +Z; `[1,0,0]`,`[0,0,1]` → **-Y**). Named planes: `"XY"` → +Z, `"XZ"` → +Y (sketch y = world -Z), `"YZ"` → +X. Options verified: `"direction":"negative"`, `"direction":"symmetric"` (distance = total), `"start_offset":"2 mm"`, `"through_all":true`, `"taper":"-8 deg"` (narrows towards the far end), plane `"offset":"5 mm"` with a named plane `[02f] [05e]`.

Fragile alternative `[01a]`: `solid.box` (`length`=X, `width`=Y, `height`=Z, `corner` or `center`) + `solid.fillet` with four numeric picks on the vertical edges — breaks under `--param` (see section 3). Use only inside a generator.

### 4.2 Hollowing

Pocket cut — different floor and wall thickness, no picks, fast `[02c]`:
```json
{"command":"sketch.create","params":{"plane":{"origin":[0,0,"flr"],"x_dir":[1,0,0],"y_dir":[0,1,0]},"name":"sk_pocket"}},
{"command":"sketch.rectangle.rounded","params":{"p0":["wall","wall"],"p1":["L-wall","W-wall"],"radius":"R-wall"}},
{"command":"sketch.finish","params":{}},
{"command":"solid.extrude","params":{"sketch":"sk_pocket","distance":"H","operation":"cut","targets":["base"],"name":"base_pocket"}}
```
Shell — one thickness everywhere, follows rounded bottom edges `[02b] [02d] [07g]`:
```json
{"command":"solid.shell","params":{"body":"base","faces":["F2:top"],"thickness":"wall"}}
```
- `faces` = faces to open (name or numeric point); `"faces":[]` = closed hollow body; `"direction":"outside"` grows the walls outwards (bbox grows by the thickness) `[02e]`.
- Thicker floor after a shell: `{"command":"solid.offset_face","params":{"body":"base","faces":["F3:inner(F2:start)"],"distance":"1 mm"}}` (positive = that face moves along its outward normal, i.e. the floor gets 1 mm thicker) `[02g]`.
- One closed hollow body cut in two matching halves `[05f]`:
```json
{"command":"solid.shell","params":{"body":"case","faces":[],"thickness":"wall"}},
{"command":"solid.split_body","params":{"body":"case","plane":{"origin":[0,0,"zs"],"normal":[0,0,1]},"body_names":["lower"]}}
```
  The part on the +normal side keeps the name `case`; the other part gets `body_names[0]`. Rename with `{"command":"body.rename","params":{"body":"case","name":"upper"}}`.

### 4.3 Cut-outs (all parametric, all with `targets`)

```json
{"command":"solid.box","params":{"length":"12 mm","width":"8 mm","height":"flr+2 mm","corner":["8 mm","6 mm","-1 mm"],"operation":"cut","targets":["base"],"name":"window"}},
{"command":"solid.cylinder","params":{"diameter":"3 mm","height":"flr+2 mm","base":["L-10 mm","W/2","-1 mm"],"axis":"Z","operation":"cut","targets":["base"],"name":"hole_floor"}},
{"command":"solid.cylinder","params":{"diameter":"2 mm","height":"wall+2 mm","base":["L-wall-1 mm","W/2","H/2"],"axis":"X","operation":"cut","targets":["base"],"name":"hole_wall"}}
```
- `solid.cylinder`: `base` = centre of the starting end, it grows along +`axis` (`"X"|"Y"|"Z"` or a vector). No tool body is left behind by `operation: cut|join`.
- Countersunk / counterbored screw hole with an expression position on a face `[09b]`:
  `{"command":"solid.hole","params":{"position":["8 mm","W/2",0],"diameter":"2.4 mm","type":"countersink","cs_diameter":"4.6 mm","cs_angle":"90 deg","targets":["base"],"name":"screw_hole"}}` (the position must lie on a face; here the underside Z=0).

USB-C style slot through the Y=0 wall — rounded rectangle in a sketch lying in the wall, plane origin = slot centre `[03a_cutouts_roundrect_slot]`:
```json
{"command":"sketch.create","params":{"plane":{"origin":["ux","wall/2","uz"],"x_dir":[1,0,0],"y_dir":[0,0,1]},"name":"sk_usb"}},
{"command":"sketch.rectangle.rounded","params":{"p0":["-uw/2","-uh/2"],"p1":["uw/2","uh/2"],"radius":"uh/2 - 0.01 mm"}},
{"command":"sketch.finish","params":{}},
{"command":"solid.extrude","params":{"sketch":"sk_usb","distance":"wall+2 mm","direction":"symmetric","operation":"cut","targets":["base"],"name":"usb_slot"}}
```
For the wall at X = L use `"origin":["L-wall/2","uy","uz"],"x_dir":[0,1,0],"y_dir":[0,0,1]` (sketch x = world Y, sketch y = world Z) `[06b]`. Primitive-only version (box + two `axis:"Y"` cylinders) gives the same volume `[03d]`.

Grid of small holes — pattern a named cut feature (counts must be unitless parameters or numbers) `[03e]`:
```json
{"command":"solid.cylinder","params":{"diameter":"hd","height":"flr+2 mm","base":["gx-(nx-1)*pitch/2","gy-(ny-1)*pitch/2","-1 mm"],"operation":"cut","targets":["base"],"name":"mic_hole"}},
{"command":"solid.pattern.rectangular","params":{"features":["mic_hole"],"dir1":[1,0,0],"count1":"nx","spacing1":"pitch","dir2":[0,1,0],"count2":"ny","spacing2":"pitch","name":"mic_grid"}}
```
Alternative: many `sketch.circle.center` in one sketch + one extrude cut `[03f]` (same result).

Mirror a named cut/join feature to the other side `[09b]`:
`{"command":"solid.mirror","params":{"features":["side_win"],"plane":{"origin":["L/2",0,0],"normal":[1,0,0]},"name":"side_win_r"}}`

Cut with a separate tool body and uniform clearance (tool is consumed unless `keep_tools:true`) `[09b] [09c]`:
`{"command":"solid.combine","params":{"target":"base","tools":["tool"],"operation":"cut","offset":"0.2 mm"}}`

### 4.4 Adding material inside `[04a]`

```json
{"command":"solid.cylinder","params":{"diameter":"5 mm","height":"4 mm + 0.1 mm","base":["10 mm","10 mm","flr - 0.1 mm"],"operation":"join","targets":["base"],"name":"post"}},
{"command":"solid.cylinder","params":{"diameter":"2 mm","height":"4 mm","base":["10 mm","10 mm","flr + 0.6 mm"],"operation":"cut","targets":["base"],"name":"post_hole"}},
{"command":"solid.box","params":{"length":"20 mm","width":"2.2 mm","height":"1.5 mm","corner":["20 mm","W-wall-2 mm","6 mm"],"operation":"join","targets":["base"],"name":"ledge"}},
{"command":"solid.box","params":{"length":"1.2 mm","width":"W-2*wall+0.4 mm","height":"3 mm","corner":["40 mm","wall-0.2 mm","flr-0.1 mm"],"operation":"join","targets":["base"],"name":"rib"}},
{"command":"solid.box","params":{"length":"1 mm","width":"6 mm","height":"1 mm","corner":["wall-0.2 mm","W/2-3 mm","H-3 mm"],"operation":"join","targets":["base"],"name":"nub"}}
```
- A join that does not touch the target succeeds with warning `the joined piece doesn't touch 'base', so 'base' is now in 2 separate pieces` and `kernel.shells: 2` in eval — check for it.
- `plastic.boss` and `plastic.rest` work and look good (post with hole, root fillet and ribs; round or rectangular pad) but need a **numeric** `position` on a planar face `[04b]`:
```json
{"command":"plastic.boss","params":{"position":[20,20,1.2],"body":"base","diameter":"5 mm","height":"5 mm","hole_diameter":"2 mm","hole_depth":"4 mm","fillet":"0.5 mm","ribs":4,"rib_thickness":"0.8 mm","rib_length":"2 mm","rib_offset":"1 mm","name":"boss1"}},
{"command":"plastic.rest","params":{"position":[45,10,1.2],"body":"base","width":"4 mm","height":"2 mm","name":"rest_round"}},
{"command":"plastic.rest","params":{"position":[45,28,1.2],"body":"base","width":"2 mm","length":"8 mm","along":[1,0,0],"height":"2 mm","name":"rest_rect"}}
```
  With `--param flr=2` they fail (`no planar face there` / `the plastic feature's placement is no longer on its body face`), also when `direction` is given `[04d]`. Use them only from a generator; plain cylinders/boxes are the parametric choice.

### 4.5 Mating two shells

Setup used below: `base` Z 0..H open at the top; `lid` Z H..H+Hl open at the bottom; both rims are the ring between inset 0 and inset `wall` at Z = H.

**Manual lip + rabbet (recommended: no picks, survives every parameter change)** `[05c]`:
```json
{"command":"sketch.create","params":{"plane":{"origin":[0,0,"H"],"x_dir":[1,0,0],"y_dir":[0,1,0]},"name":"sk_lip"}},
{"command":"sketch.rectangle.rounded","params":{"p0":["wall-lipw","wall-lipw"],"p1":["L-wall+lipw","W-wall+lipw"],"radius":"R-wall+lipw"}},
{"command":"sketch.rectangle.rounded","params":{"p0":["wall","wall"],"p1":["L-wall","W-wall"],"radius":"R-wall"}},
{"command":"sketch.finish","params":{}},
{"command":"solid.extrude","params":{"sketch":"sk_lip","distance":"liph","operation":"join","targets":["base"],"name":"lip"}},

{"command":"sketch.create","params":{"plane":{"origin":[0,0,"H"],"x_dir":[1,0,0],"y_dir":[0,1,0]},"name":"sk_rabbet"}},
{"command":"sketch.rectangle.rounded","params":{"p0":["wall-lipw-gap","wall-lipw-gap"],"p1":["L-wall+lipw+gap","W-wall+lipw+gap"],"radius":"R-wall+lipw+gap"}},
{"command":"sketch.rectangle.rounded","params":{"p0":["wall","wall"],"p1":["L-wall","W-wall"],"radius":"R-wall"}},
{"command":"sketch.finish","params":{}},
{"command":"solid.extrude","params":{"sketch":"sk_rabbet","distance":"liph+gap","operation":"cut","targets":["lid"],"name":"rabbet"}}
```
Result: lip on the inner `lipw` of the base rim, `liph` tall; the lid gets a step that is `gap` wider and `gap` deeper; outer rims touch (interference 0, nearest distance 0). Add `"taper":"-8 deg"` to the lip extrude for a lead-in `[05e]`.

**`plastic.lip` gives exactly the same geometry** (same volumes as the manual recipe) but needs a numeric point on the rim face, and because both rims share that point, `body` is mandatory `[05a]`:
```json
{"command":"plastic.lip","params":{"face":[30,0.8,12],"body":"base","width":"lipw","height":"liph","type":"lip","side":"inside","name":"lip"}},
{"command":"plastic.lip","params":{"face":[30,0.8,12],"body":"lid","width":"lipw","height":"liph","type":"groove","gap":"gap","side":"inside","name":"groove"}}
```
`side: inside` = the band runs along the inner rim edge. The groove is `width+gap` wide and `height+gap` deep and is open towards the inside (a step, not a closed channel). It follows `parameters.change` made afterwards `[05b]` but fails under `--param H=20` (`placement is no longer on its body face`).

**Snap bumps on the lip + recesses in the lid** (manual, parametric; used in `example_case.py`, interference 0):
```json
{"command":"solid.box","params":{"length":"bumpl","width":"bumph+0.2 mm","height":"0.8 mm","corner":["L/2-bumpl/2","wall-lipw-bumph","H+liph-1.2 mm"],"operation":"join","targets":["base"],"name":"bump_front"}},
{"command":"solid.mirror","params":{"features":["bump_front"],"plane":{"origin":[0,"W/2",0],"normal":[0,1,0]},"name":"bump_back"}},
{"command":"solid.box","params":{"length":"bumpl+0.6 mm","width":"bumph+0.1 mm+gap","height":"1.1 mm","corner":["L/2-bumpl/2-0.3 mm","wall-lipw-gap-bumph-0.1 mm","H+liph-1.35 mm"],"operation":"cut","targets":["lid"],"name":"recess_front"}},
{"command":"solid.mirror","params":{"features":["recess_front"],"plane":{"origin":[0,"W/2",0],"normal":[0,1,0]},"name":"recess_back"}}
```
(the lid wall outside the rabbet is only `wall-lipw-gap` thick; the recess takes `bumph+0.1` of it — keep `wall ≥ 2 mm`.)

**`plastic.snap_fit`** makes a cantilever hook; numeric `position` on a planar face `[05d]`:
```json
{"command":"plastic.snap_fit","params":{"position":[30,2.5,18.8],"body":"lid","hook":[0,-1,0],"length":"11 mm","thickness":"1.2 mm","width":"6 mm","catch_depth":"0.8 mm","catch_length":"1.5 mm","name":"snap1"}}
```
What it produced: arm standing square out of the picked face (here the lid's inner ceiling, so it hangs down 11 mm), `width` centred on `position` (X 27..33), `thickness` measured from `position` **away from** the hook direction (Y 2.5..3.7), and at the tip a catch sticking out `catch_depth` in the `hook` direction (to Y 1.7) over the last `catch_length`, with a sloped lead-in on the tip side and a flat retaining face towards the root. It does **not** make the matching window/ledge in the other shell — cut that yourself. Options: `direction`, `base_height`, `new_body: true`.

### 4.6 Cantilever "flexure button" in a wall `[06a]`

Tongue in the Y=0 wall, rooted at `z0`, free at the top, `tw` wide, `tl` long, slot width `sw`, pressed from outside; nub on the inside:
```json
{"command":"solid.box","params":{"length":"sw","width":"wall+2 mm","height":"tl","corner":["bx-tw/2-sw","-1 mm","z0"],"operation":"cut","targets":["base"],"name":"flex_slot_l"}},
{"command":"solid.box","params":{"length":"sw","width":"wall+2 mm","height":"tl","corner":["bx+tw/2","-1 mm","z0"],"operation":"cut","targets":["base"],"name":"flex_slot_r"}},
{"command":"solid.box","params":{"length":"tw+2*sw","width":"wall+2 mm","height":"sw","corner":["bx-tw/2-sw","-1 mm","z0+tl"],"operation":"cut","targets":["base"],"name":"flex_slot_top"}},
{"command":"solid.box","params":{"length":"tw","width":"wall","height":"2 mm","corner":["bx-tw/2","0.8 mm","z0"],"operation":"cut","targets":["base"],"name":"flex_hinge_relief"}},
{"command":"solid.cylinder","params":{"diameter":"nubd","height":"nubh+0.2 mm","base":["bx","wall-0.2 mm","z0+tl-nubd/2-0.5 mm"],"axis":"Y","operation":"join","targets":["base"],"name":"flex_nub"}}
```
`flex_hinge_relief` thins the root to 0.8 mm from the inside (optional). For a tongue in a floor/face swap the axes: slots are boxes through Z (`"height":"flr+2 mm"`, corner Z `"-1 mm"`), the nub is an `axis:"Z"` cylinder starting at `"flr-0.2 mm"` `[06b]`. Result stays one closed body, `shells: 1`.

### 4.7 Fillets and chamfers

```json
{"command":"solid.fillet","params":{"body":"base","edges":[[30,0,0]],"radius":"rb","name":"bottom_round"}},
{"command":"solid.chamfer","params":{"body":"base","edges":[[30,40,12]],"distance":"0.4 mm","name":"rim_chamfer"}}
```
- `tangent_chain` defaults to **true**: one pick on the bottom edge of a rounded-rectangle body rounds the whole loop through the four corner arcs. `"tangent_chain": false` rounds only the picked straight piece and warns (`8 edges ... are still sharp`) `[07d]`.
- **Best order: outer block → outer fillets/chamfers → pocket → lip → cut-outs and added features.** On the plain block the pick is trivial (`[L/2, 0, 0]`), the chain is unbroken, and later cuts simply cut through the round `[07f]`. (`example_case.py` does this.)
- Filleting after the cuts also works: a notch through the bottom edge just interrupts the chain and both parts get rounded `[07a] [07b]`; after a pocket the radius is limited by the material behind the edge.
- Typical failures (all name the fix):
  - `the round of radius 5 mm on the edge at (...) would cut through the material behind it into the hollow at (...) and open the part; the largest radius that fits is 4.759592 mm`
  - `the fillet is larger than the faces beside its edges allow ...; the largest radius that fits is 20 mm`
  - `no edge at [60, 0, 6]: the nearest edge is 6.000 mm away` (stale numeric pick)
- `"fit": "reduce"` shrinks a radius that does not fit instead of failing: 7 mm asked → warning `the radius is reduced to 4.759 mm, the largest that fits these edges` and `radii_applied` in the step reply `[07h]`. Careful: "largest that fits" leaves a wall of about zero thickness at that spot.
- `{"body":"base","index":0}` works as a pick `[09b]`, but indices change whenever the topology changes — only use an index you just read from `model.edges`.

### 4.8 Keyring lug (tab with hole on the Y=W wall, at the bottom) `[08a]`

```json
{"command":"sketch.create","params":{"plane":{"origin":[0,0,0],"x_dir":[1,0,0],"y_dir":[0,1,0]},"name":"sk_lug"}},
{"command":"sketch.rectangle.rounded","params":{"p0":["lugx-lugw/2","W-1 mm"],"p1":["lugx+lugw/2","W+lugl"],"radius":"min(lugw, lugl+1 mm)/2 - 0.05 mm"}},
{"command":"sketch.circle.center","params":{"center":["lugx","W+lugl-lugw/2"],"diameter":"lughole"}},
{"command":"sketch.finish","params":{}},
{"command":"solid.extrude","params":{"sketch":"sk_lug","distance":"lugt","operation":"join","targets":["base"],"name":"lug"}}
```
The outline overlaps 1 mm into the wall so that it fuses; the circle becomes the hole. Primitive version (box + cylinder join + cylinder cut) in `[08b]`.

### 4.9 Several bodies, move/copy/mirror, export `[09a]`

```json
{"command":"solid.box","params":{"length":6,"width":4,"height":3,"corner":[5,5,"flr"],"body_name":"clip"}},
{"command":"solid.move","params":{"bodies":["clip"],"copy":true,"translate":["20 mm",0,0],"body_name":"clip_copy"}},
{"command":"solid.move","params":{"bodies":["lid"],"copy":true,"axis":[1,0,0],"origin":[0,"W/2","H+Hl/2"],"angle":"180 deg","translate":["L+10 mm",0,"-H"],"body_name":"lid_print"}},
{"command":"solid.mirror","params":{"bodies":["clip"],"plane":{"origin":["L/2",0,0],"normal":[1,0,0]},"body_name":"clip_r"}},
{"command":"appearance.assign","params":{"bodies":["base"],"color":"#3a7bd5"}},
{"command":"appearance.assign","params":{"bodies":["lid"],"color":[240,160,40],"opacity":0.5}},
{"command":"file.export_stl","params":{"path":"/home/karan/ardino/hardware/case/out/base.stl","bodies":["base"]}},
{"command":"file.export_stl","params":{"path":"/home/karan/ardino/hardware/case/out/lid.stl","bodies":["lid_print"],"quality":"fine"}},
{"command":"file.export_step","params":{"path":"/home/karan/ardino/hardware/case/out/case.step","bodies":["base","lid"]}},
{"command":"file.export_3mf","params":{"path":"/home/karan/ardino/hardware/case/out/plate.3mf","bodies":["base","lid_print"]}}
```
- `solid.move`: rotation (`axis`, `origin`, `angle`) is applied first, then `translate`; `copy:true` keeps the original. The second line above turns the lid upside-down about an X-parallel axis through its middle and lays it on Z=0 beside the base (verified bbox Z 0..Hl). A copy made after `appearance.assign` keeps the colour.
- `solid.mirror bodies` makes a new body (default name `clip (2)`), the original stays.
- Per-body files need `file.export_*` steps with `bodies:[...]`; `run --out FILE` always writes **all** bodies (STL: one merged mesh; STEP: one named solid per body — verified `MANIFOLD_SOLID_BREP('base' …`). Omitting `bodies` in an export step also means all bodies.
- Reply of an export step: `{path, bytes, format}` (+ `warnings` sometimes for 3MF mesh quality — harmless). STL is binary. `quality`: `standard` (default; 8 k triangles for a simple tray), `fine` (≈ 10× more; the demo base is 117 k triangles / 5.9 MB), `finest`.
- A reference/dummy part (PCB, battery) is just another named body: make it with `operation` omitted (= new), colour it, never list it in `targets`, and leave it out of the export `bodies` lists `[09c]`.

## 5. Inspection

**`eval` report** — `bodies[]`: `name, bbox{min,max}, volume_mm3, area_mm2, center_of_mass, closed, faces, edges, vertices, face_types{plane,cylinder,…}, kernel{shells,faces,edges,vertices}, mass_g, density_g_cm3, material, notes`; `params[]`: `name, expression, unit, value, error`; `sketches[]`: `name, profiles, status, dof, wires_ok`; `timeline[]`: `id, type, name, error, warning, suppressed, rolled_back, ms` (+ `error_code` on a failure); `body_count`; `total{…}`. Helper: `python3 work/api/q.py script.json [iso front y=20,flip ...] [-- --param L=70]` prints one line per body/feature and writes snapshots.

**Interference** (step; read reply with `--results`) `[10a]`:
```json
{"command":"inspect.interference","params":{"bodies":["base","lid"]}}
```
→ `{"count":0,"interferences":[],"checked":2,"pairs_candidate":1,"pairs_intersected":1,"unchecked":[], …}`; on a clash `interferences:[{"a":"base","b":"clash","volume_mm3":30.0,"area_mm2":74.0,"bbox":{"min":[..],"max":[..]},"center":[..],"a_part":{…},"b_part":{…}}]`.

**Clearance / minimum distance**:
```json
{"command":"inspect.clearance","params":{"bodies":["pcb_dummy"],"against":["base","lid"],"clearance":1.0,"nearest":2}}
```
→ `{"bodies":1,"near":[…],"nearest":{"pcb_dummy":[{"body":"base","distance_mm":3.0},{"body":"lid","distance_mm":…}]},"overlaps":[…],"pairs_checked":2,"pairs_pruned":0,"pairs_reused":0,"truncated":false,"unchecked":[],"ms":…}` with `near` entries `{"a","b","distance_mm","from":[x,y,z],"to":[x,y,z]}` and `overlaps` entries `{"a","b","volume_mm3","area_mm2","bbox","center"}`. `near` lists only the pairs closer than `clearance` (default 0 → only touching pairs); ask for `nearest: n` to always get each body's minimum distance to the others. Touching shells report `distance_mm: 0.0`; an overlapping pair appears in `overlaps` and as distance 0 `[10a] [09c]`.

**Measure**:
```json
{"command":"inspect.measure","params":{"bodies":["lid"]}},
{"command":"inspect.measure","params":{"items":[{"type":"face","body":"base","point":[30,20,1.2]},{"type":"face","body":"lid","point":[30,20,18.8]}]}}
```
→ first form: the same per-body block as eval. Second form: `{"distance_mm":17.6,"min":17.6,"max":66.7,"delta":[0,0,17.6],"from":[..],"to":[..],"angle_deg":180.0,"items":[{"type":"face","area_mm2":..,"perimeter_mm":..,"planar":true},…]}`. `{"names_only":true}` lists body names.

**Snapshots**
```bash
$SC snapshot $D/case.json --out $D/a.png --width 900 --height 700 --view iso --no-grid --no-axes \
    --body lid:opacity=0.25,color=#ff8800 --body base:color=#2266cc
$SC snapshot $D/case.json --out $D/b.png --no-grid --section y=20,flip          # cut-away
$SC snapshot $D/case.json --out $D/c.png --no-grid --section x=30 \
    --camera '{"target":[30,2,13],"yaw":-1.5708,"pitch":0,"distance":14}'       # zoomed section detail
```
- Standard views (verified): `front` = camera on the -Y side (X to the right, Z up); `back` = camera on +Y (X to the **left**); `top` = X right, Y up; `bottom` = X right, Y **down**; `iso` = camera at the +X / -Y / +Z corner (so a feature on the +Y or -X side is hidden — use `--camera`). `left` = camera on -X (Y to the left), `right` = camera on +X (Y to the right).
- `--camera`: angles in radians, distances in mm. Observed convention: camera position = `target + distance·(-sin yaw·cos pitch, -cos yaw·cos pitch, sin pitch)`; yaw 0 = looking along +Y (same as `front`), yaw +π/2 = camera on -X looking +X, yaw -π/2 = camera on +X, yaw ≈ π = camera on +Y (back); pitch > 0 = from above, pitch < 0 = from below (e.g. underside: `"yaw":0.6,"pitch":-0.6`). `distance` is the zoom (≈ 2× the model size for a full view, 10–15 for a wall detail).
- `--section x=30` keeps X < 30, `y=20` keeps Y < 20, `z=16` keeps Z < 16; append `,flip` to keep the other side. Cut faces are hatched in each body's colour. Match camera and section: to see a `y=..,flip` cut use `front`/yaw 0; for `x=30` use yaw -π/2; for `x=30,flip` yaw +π/2.
- `--body NAME:opacity=0..1,color=#rrggbb` (repeatable) overrides one body's look for the picture; opacity 0 still draws its edges. `--tool NAME` draws that body solid and the rest see-through.
- Unknown view → `no named view 'nosuch' (standard views: iso, front, back, top, bottom, left, right ...)`.

## 6. Failure behaviour

- **A script step is refused** (bad params, missing pick, unknown parameter): the run stops there, exit 1, nothing is written, also with `--allow-errors`. stderr: `error: step 6 (solid.fillet): invalid parameters for 'solid.fillet': no edge at [60, 0, 6]: ...`. With `--results`, stdout is `{"error":{"step":6,"command":"solid.fillet","error":"..."},"results":[replies of the steps before it]}`. The step number is the 1-based index in the JSON array.
- **A timeline feature fails later** (e.g. a `parameters.change` makes an earlier fillet impossible) `[FAIL_12a]`: the `parameters.change` reply carries `"errors":[{"feature":"corner_round","error":"..."}]`; `run` exits 1, prints nothing on stdout and writes no files: `error: 1 timeline feature(s) failed, so nothing was written (--allow-errors writes the bodies anyway): corner_round: ...`. `eval` still prints the full report (failing feature has `error` + `error_code` in `timeline[]`) and exits 1. With `--allow-errors` both exit 0 and the outputs are written with the failed feature simply missing — do not use it for final exports.
- **Silent non-errors to check yourself**: a cut that misses its target (`changed_bodies: []` in the step reply), a join that does not touch (warning + `shells: 2`), an unknown key without `--param-check` (ignored; `warn` prints `step 4: unknown key 'bodyname'; did you mean 'body_name'?`, `strict` stops).
- Feature names make errors readable: the message names the feature (`corner_round`), so name every feature.

## 7. Saving a design for the desktop app

```bash
$SC run $D/case.json --param-check strict --save /home/karan/ardino/hardware/case/out/case.sc
$SC eval /home/karan/ardino/hardware/case/out/case.sc        # re-opens it: same bodies, same named features, 0 errors
```
The `.sc` (a zip container) keeps the parameters with their expressions, the sketches, every named feature of the timeline, the body names and colours (verified by re-opening with `eval` / `run design.sc --out …` / `snapshot --in` / `script`: 36 features for the demo, parameters `L`, `W`, … intact, colours shown in the snapshot). Inspect steps and export steps are not part of the timeline. Not verified here: opening in the GUI itself (headless session).

## 8. Gotchas / does not work

- Expressions in edge picks, face picks, `plastic.*` `position`/`face`, and `sketch.slot.center_to_center` `p0`/`p1` → refused. (`FAIL_01c`, `FAIL_02a`, `FAIL_04c`, `FAIL_03a`)
- `--param` overrides + numeric picks → stale picks (section 3). `plastic.lip/boss/rest/snap_fit` are the most sensitive: any change that moves their face breaks them.
- Parameter named `floor` (or any function name) → refused. Unitless counts need `"unit": ""`.
- No `if`, no comparisons in expressions.
- `sketch.rectangle.rounded` radius equal to half the short side → refused; use `- 0.01 mm`. (`FAIL_03b`)
- `cut`/`join` without `targets` affects every body in the way. `targets` naming a missing body → `'targets' must list existing bodies`.
- `solid.shell` has a single thickness; per-wall thickness = pocket cut, or shell + `solid.offset_face`.
- `solid.split_body` `body_names` names only the *new* piece; the +normal piece keeps the old name.
- `solid.box` with a negative size silently builds on the other side; with a zero size it errors.
- `run --out` cannot export a single body; use `file.export_*` steps. `eval` runs those steps too (files get written).
- `--section` with a bare `{"origin":[..],"normal":[..]}` JSON was refused (`'plane' must be XY, XZ, YZ, a construction plane name or id, or {origin, normal}`); the `x=`/`y=`/`z=` forms are enough for box-like cases.
- `--section y=20` on a part viewed with `--view iso` shows the uncut outside (the kept half hides the cut); add `,flip`.
- Lid/base rims coincide at Z = H, so any pick there needs `body`.
- `plastic.snap_fit` only makes the hook, not its counterpart.
- Flatpak sandbox: paths outside `/home/karan/ardino/hardware` are invisible; relative paths fail.

## 9. Files in `work/api/`

- `example_case.py` → `example_case.json`: complete demo (two shells with outer rounds, pockets, lip + rabbet, snap bumps + recesses, USB slot, flexure button, standoffs, keyring lug, window, hole grid, colours, interference + clearance checks, flipped print copy, per-body STL / STEP / 3MF export). `python3 example_case.py L=75 W=48 wall=2.4` regenerates with other sizes (verified to rebuild cleanly); `EXPORT=0` skips the export steps. Outputs in `work/api/out/` (`example_case.sc`, `example_base.stl`, `example_lid.stl`, `example_case.step`, `example_plate.3mf`).
- `mk.py` (tiny JSON-building helpers), `q.py` (eval summary + snapshots), `stlbbox.py` (triangle count and bbox of a binary STL, to check what an export contains), `verify_notes.py` (runs every JSON snippet of this file behind a suitable prefix with `--param-check strict`; all 21 pass).
- `01*`…`13*` + `FAIL_*`: the individual experiments referenced above, with their PNG snapshots. `_commands.json` = full `sc commands` dump (search it for a command's one-paragraph `params` doc), `_docs/` = some `sc commands --id` dumps.
