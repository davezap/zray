# zray lighting

Changes to how light behaves. Speed-ups are in [OPTIMIZATIONS.md](OPTIMIZATIONS.md), surfaces in
[MATERIALS.md](MATERIALS.md), and costs in [FEATURE_COSTS.md](FEATURE_COSTS.md).

### 1. Soft shadows

**Before:** each lamp was a single point, so a spot was either lit or not, and every shadow had a razor-sharp edge.

**Why that looks wrong:** a real lamp has a size. At the edge of a shadow you can see part of the lamp, so you get part
of its light. The further the shadow falls from the thing casting it, the wider that blurry edge.

**The usual way:** fire many rays at different spots on the lamp and count how many get through. That's slow, and with
too few rays the edges turn grainy.

**After:** it's worked out directly, with no extra rays. From the shaded point the lamp looks like a disc. Where the
shadow ray crosses the plane of something in the way, that disc has shrunk to `lamp size x (1 - t)`, with t = how far along
the ray that is. The hard-shadow test already found where the middle lands. So the question becomes "how much of this
disc is inside this rectangle?", which is a few multiplies and a smooth curve. Balls work the same way.

* Shares from the sides of one object are added, because they sit side by side in front of the lamp.
* The box, the ball and the room are separate things that can overlap, so what each lets through is multiplied.
  That's a guess, and it's the main source of error.
* The shadow cache still works. Cells that are fully lit or fully dark are looked up, and the blurry parts are worked
  out live.

**Checked:** compared with a slow version firing 100 rays at every lamp (about 7 seconds a frame), with lights 1, 5
and 6 on and reflections off, from 3 camera positions. At normal lamp size 0.1 to 1.1% of pixels differed by more than
2/255, and at 4 times the size 0.4 to 5.8%. With softness 0 the picture is bit-identical to the one before this change.

**Cost:** about 5 ms a frame with 1 light and 13 to 17 ms with 10, at 16 threads. Hard shadows can stop at the first
thing in the way. Soft ones have to find everything that covers part of the lamp.

**Using it:** key **D** steps the lamp size through 0 (hard), 1, 2 and 4. Each light can have its own `"size"` in
`world.json` (its radius, 5 if left out), which also sets the size of the ball drawn for it.

**Not done:** a highlight doesn't grow with the lamp.

> **Lesson:** before making many samples cheaper, ask whether the average has a formula. A good approximation of the
> exact answer can beat a noisy estimate on both speed and looks.

### 2. Ambient light

**Before:** a spot no lamp could reach was pure black.

**Why that looks wrong:** light bounces. In a real room a little of it reaches everywhere from all directions.

**After:** every surface gets a faint light from all round, one colour from above (cool) and another from below (warm, as
if off the wooden floor). A surface facing halfway gets a mix. The colours are `"ambient"` in `world.json`; without that
entry shadows are black, as before. Key **E** switches it. The cost is too small to measure.

### 3. Corner shading (ambient occlusion)

**Before:** ambient light alone is flat. Corners, and the floor under the ball, were as bright as anywhere else.

**After:** each spot's ambient light is scaled by how open it is, meaning how much of its view isn't blocked by something
within 100 units. That's two jobs:

* **Things that don't move** are worked out once at start-up, on a grid with a point every 5 units over every surface:
  341,000 points, 128 rays each. It takes about 0.6 seconds on all threads. Drawing just blends the four nearest points.
* **The ball and the box** move, so what they block is worked out live. How much of the view a ball blocks has a short
  formula, and the spinning box is treated as a ball of about its size, because nobody can tell.

Grid points hidden under something, like the wall behind the poster, are filled in from their neighbours. Otherwise
blending would let them show round its edges.

Key **J** switches it. With ambient light off, the picture is bit-identical to the one before these two changes.

**Cost** (ms per frame, lights 5 and 6, best of 4 at 16 threads and 3 at 1):

| | Start, 16 threads | Start, 1 thread | Mirror, 16 threads | Mirror, 1 thread |
|---|---|---|---|---|
| Neither | 35.7 | 341.5 | 37.9 | 360.1 |
| + ambient light | 36.1 | 338.0 | 37.3 | 355.6 |
| + corner shading | 38.2 | 374.1 | 43.1 | 390.6 |

**Not done:** only the ambient light is shaded, so corners in direct lamplight change little. That's also how it works in
life. The plinth and the vending machine don't shade the moving box or ball.

> **Lesson:** split a problem into the part that never changes and the part that does. The first can be slow and
> careful, because it's only done once. The second can be a rough guess, because it's small and moving.

### 4. A glass ball

**Before:** everything was solid. A ray stopped at the first thing it hit, or bounced off it.

**After:** a ball whose material has `"glass"` lets rays through and bends them. The number says how strongly: 1.33 is
water, 1.5 glass, 2.4 diamond. Key **U** switches the ball off and on. There's one by the poster.

* **Bending.** A ray bends going in and again coming out (Snell's law). In a ball the second bend mirrors the first, so
  the way out is a formula and nothing has to be searched for. That's why the room appears upside down in it.
* **Reflection.** Glass reflects about 4% face on and nearly everything at a glancing angle, so the rim is brighter
  (the Fresnel effect, by Schlick's formula). Too faint to see means not traced, as with other reflections.
* **Its shadow.** The ball is a lens, so the light it catches is squeezed into a bright spot inside the shadow. The
  thin lens formula gives the width of the beam where it lands, and narrower means brighter. No extra rays.

**Checked:** with the ball off, the picture is bit-identical to the version before, from three cameras. With it on,
the AVX2 and plain loops agree.

**The bright spot is an approximation.** Compared with 200,000 rays traced through a ball of radius 32 with the lamp 300
away (brightness in the middle, 1 = no ball there):

| Surface behind the ball's centre | Traced | Formula |
|---|---|---|
| 33 | 19 | 5.2 |
| 50 (about where it focuses) | 191 | 5.1 |
| 100 | 3.1 | 2.8 |
| 200 | 0.4 | 0.5 |

So it's close at a distance, and much too dim near the focus. The brightness is capped at about 5 on purpose, because
anything brighter would only be cut off by the screen. The thin ring a real ball throws is missing.

**Cost** (ms per frame, lights 5 and 6, best of 4 at 16 threads and 2 at 1):

| | Start | Facing the mirror | Near the ball | Ball fills about a fifth of the view |
|---|---|---|---|---|
| 16 threads, no ball | 40.8 | 43.1 | 52.1 | 46.3 |
| 16 threads, ball | 45.1 | 46.3 | 59.3 | 66.5 |
| 1 thread, no ball | 374.3 | 352.4 | 416.0 | 405.1 |
| 1 thread, ball | 406.0 | 378.4 | 556.1 | 555.0 |

Compare within this table only: the laptop ran a little slower than when the tables above were made.

**Not done:** the edges of things seen through the ball are a bit jagged, because it squeezes a lot of room into few
pixels. Only balls can be glass. The ball gets no corner shading under it, and light isn't split into colours.

> **Lesson:** bending the light is cheap. The cost is that every pixel of glass shows another piece of the room, and
> that has to be lit and shadowed like any other.

### 5. Fog and light shafts

**Before:** the air was perfectly clear. Light only showed where it landed.

**After:** mist in the air hides distant things a little and catches light on its way past. Lamps glow, spotlights show
their beams, and the box and the ball leave dark shafts in the air. Key **I** steps the thickness: x1, x2, x4, off. It's
set by `"fog"` in `world.json`: `density` is the share of light lost per unit of distance, `light` is how brightly the
mist shows up the lamps, and `reach` is how far from a lamp its light in the air is half as strong.

**The usual way** is to step along every ray and ask at each step whether each lamp can be seen. Few steps look grainy
and many are slow.

**This way has no steps.** Both halves of the problem have exact answers:

* The shadow behind a flat panel is a solid with flat sides: the panel, and one side through the lamp and each of its
  four edges. Finding where a ray goes in and out takes one division per side. Behind a ball it's a cone, so a square root.
* The light caught between two points on a ray is an angle, so one arctangent.

So the answer is the light caught along the whole ray, less what each shadow would have caught. A spotlight's soft edge
is four cones inside each other.

**Making it fast:** the first version cost 26 ms at the start and 37 ms facing the mirror. Two things helped:

* Most shadows are nowhere near a given 40 x 40 tile of the screen, and a look at the tile's corners rules them out. The
  same works for what a flat mirror shows in that tile. This changes nothing in the picture.
* Fog is smooth, so it's worked out for every second pixel and blended, except where neighbours show different things.

**Checked:** against the slow way, with 1,000 steps on every ray and no blending. From four views, with lamps and
spotlights, no pixel differs by more than 3 levels out of 255. The slow way takes over 3 seconds a frame.
With fog off the picture is bit-identical to the version before, and the AVX2 and plain loops agree.

**A bug worth remembering:** colours here are stored a, b, g, r, and the fog first filled them in as r, g, b. Red and
blue were swapped on every second pixel. The slow check had the same mistake, so the two agreed perfectly. It only came
to light by looking at the picture.

**Cost** (ms per frame, lights 5 and 6, best of 3 at 16 threads, one run at 1):

| | Start | Facing the mirror | Lamp behind the box |
|---|---|---|---|
| 16 threads, clear | 45.6 | 48.2 | 37.5 |
| 16 threads, fog | 55.8 | 64.9 | 47.6 |
| 1 thread, clear | 420.7 | 426.8 | 368.0 |
| 1 thread, fog | 565.0 | 503.1 | 417.9 |

**Not done:** shafts have hard edges, whatever the lamp size (the glow through them still fades smoothly). The glass ball
leaves no shaft. Light bounces once in the mist, not many times.

> **Lesson:** before taking a thousand small steps, check whether the answer has a formula. And a check that shares code
> or assumptions with what it checks can agree with it and still be wrong.

### 6. Sky, sun and an outdoor scene

**Before:** a ray that hit nothing got a colour made straight from its direction: x became red, y blue and z green.

**After:** a sky with a horizon, a sun you can move, and ground that runs out to meet it. `outdoor.json` is a small scene
to try it in. Key **F1** swaps indoors and outdoors, and holding **Q** or **W** moves the time of day. A world file can also be
named on the command line.

**The sky's colour** comes from why skies look the way they do. Air scatters blue more than red, so the thin air overhead
is blue, and the long path near the horizon goes pale. At sunset the sunlight has lost its blue on the way. Mist scatters
all colours forwards, which makes the glow round the sun. It's a simplified model, tuned by eye, not a measured one.
How strong each part is depends only on how high you look, so it's worked out for 257 heights when the sun moves.

**The sun is a lamp 100,000 units away**, and half a degree or so across. That's the whole trick: soft shadows, shadow
masks, highlights, the bright spot behind the glass ball and shafts in the fog all worked at once. Only two things needed
their own version, because squares of numbers that big lose their small digits: hard-edged ball shadows, and ball shadows
in the fog, which become a tube instead of a cone.

**Other parts:**

* The soft light from all round now takes its colours from the sky and the sunlit ground, and changes with the hour.
* Distant things fade into the colour of the sky behind them, so the ground meets the horizon smoothly.
* The shadow masks wait until the sun has been still for 10 frames. Working them out again for every frame of a moving
  sun would cost far more than they save.
* The grass uses smaller copies of its texture far away, or it would sparkle. Only materials with `"blend"` do this.
* The ground is five flat panels. The four big ones reach 30,000 units and get no shadow masks or corner shading grid.

**Checked:** AVX2 and plain loops agree, indoors and out. Shadow masks on or off differ by at most 1 level in 255, and so
do the sun's shafts against 1,000 steps a ray. Indoors, two of three views are bit-identical to before. In the third, about 200
pixels changed: hairline cracks where walls meet used to show as dark specks, and a ray that slips through one now gets
two more tries a hair to each side.

**Cost** (ms per frame, best of 3 at 16 threads, one run at 1):

| | Start | Facing the mirror | Mostly sky |
|---|---|---|---|
| 16 threads, no haze | 23.5 | 32.1 | 12.8 |
| 16 threads, haze | 30.5 | 45.8 | 16.5 |
| 1 thread, no haze | 226.4 | 257.4 | 98.6 |
| 1 thread, haze | 289.1 | 341.0 | 117.0 |

Outdoors is about twice as fast as the room (59 ms at its start with fog): there's one lamp instead of two, and a ray that
reaches the sky is finished.

**Fixed afterwards: shadows that faded out towards sunset.** They were always worked out, but the ground was lit as a flat
sheet, and a low sun only skims a flat sheet. So sunlit grass was hardly brighter than grass in shade. Real grass stands up
and catches a low sun. A material can now say how much it does (`"upright"`), and the soft light from the sky is weaker.
The timings above were taken before this, from the old starting view; the change adds one square root per grass pixel.

**Not done:** no clouds, moon or stars. The sun reaches things straight or through glass, but a mirror doesn't throw a
patch of sunlight. The outdoor soft light isn't blocked by anything further than 100 units away.

> **Lesson:** look for a way to make the new thing a special case of something you already have. A sun could have been a
> new kind of light with its own shadows. As a far-off lamp it needed about 20 lines.

`textures/` isn't in git, except for `grass.bmp`, which was made for this scene.

### 7. One world: the room inside a hill, with a tunnel out

**Before:** two separate worlds, and key F1 to swap them.

**After:** one. The room and its corridors are inside a grassy hill. The long corridor carries on through a tunnel to a stone
entrance, with the pillars and mirror from the outdoor scene in front and hills out to the horizon. zRay still starts in
the room. **F1** is now only a short cut between the room and outside. `outdoor.json` is gone, as everything in it but the
spinning box and the panda ball (the room has those) is in `world.json`.

**The room wasn't touched.** Its far corridor never had an end wall, so the tunnel starts where the corridor stopped. The first 23
objects and 10 lights in `world.json` are exactly as they were.

**The hill** is a grid of heights, worked out from a few numbers in `world.json` (`"hill"`) and made into 104,352 triangles.
The grid is 40 units apart near the hill and spreads out towards the horizon. `terrain.h` has all of it.

**Finding what a ray hits.** Testing every triangle is hopeless, so they go in a tree of boxes (a bounding-volume hierarchy). If a ray
misses a box, it skips everything inside.

| How | Outside (ms) | Hillside (ms) |
|---|---|---|
| Two boxes in each box, one tested at a time | 83.5 | 90.9 |
| Eight in each box, tested together with AVX2 | 43.2 | 47.6 |

**Keeping the sun out.** Walls only stop light that arrives from their front, so sunlight would have come straight through the
back of the ceiling. The rooms are closed except for the tunnel mouth, so there's a short cut: draw a line from the point to
the sun and see if it crosses the mouth's rectangle. If not, no sun. That's a handful of sums, and most points in the hill
need nothing more.

**The same idea keeps the room fast:**

* A ray that starts inside and hits a wall inside never looks at the hill.
* Once a frame, zRay checks whether the camera can see down to the tunnel. If it can't, the sun and everything outside are left
  out of that frame's lists.
* A lamp that can't be seen from the mouth is never asked about outside.

Without the second one the room was about 7 ms a frame slower. With it, about 2.

**Other parts:**

* The hill's own shadows are worked out at the corners of its grid when the sun moves, and blended. That's quicker than a ray per pixel,
  and it got rid of jagged edges where the hill turns away from the sun.
* The mist inside and the haze outside are different, so each ray is split where it crosses the mouth.
* Inside, daylight fades with distance from the mouth, and is exactly zero long before the room.
* Outside, you walk on the ground, so you can climb the hill. The stone front stops you.

**Checked:** 20,000 random rays through the tree against testing every triangle: none different. AVX2 and plain loops agree. The
room was compared in four views: two are bit-identical, one differs in 35 pixels and one in 671, about a line's width along the joins between
walls and floor. World files without a hill draw bit-identical pictures.

**Cost** (ms per frame, best of 3 at 16 threads, one run at 1). These were taken late in a long session, and the laptop was running
slower than for the earlier tables. Side by side, the room is about 2 ms slower than before the hill.

| | Room | Corridor | Tunnel | Outside | Hillside |
|---|---|---|---|---|---|
| 16 threads, with fog | 66.9 | 43.9 | 46.8 | 42.2 | 45.2 |
| 16 threads, no fog | 54.4 | 31.1 | 32.6 | 32.8 | 37.9 |
| 1 thread, with fog | 409 | 340 | 339 | 308 | 357 |
| 1 thread, no fog | 315 | 213 | 225 | 223 | 268 |

Loading takes about 0.14 s longer, to build the hill.

**Not done:** the mist in the tunnel doesn't catch the sunlight coming in. Pillars, the stone front and the lawn get a hard-edged
shadow from the hill. 
**Fixed afterwards: walls you could walk through.** Nothing but the stone front used to stop you. Now every wall, box and ball does.
Seen from above you're a circle 22 units in radius, pushed straight out of anything upright that you touch, so you slide
along a wall you walk into at an angle. Moves are split into steps of at most 10 units, so you can't skip past a wall in
one go. Checked with 20,000 random walks inside: nobody got out except through the tunnel mouth.

**Fixed afterwards: a floor that didn't line up.** The tunnel's floorboards and stones started at a different point in their textures from
the corridor's, and were a different size. A plane can now say where in its texture it starts (`"uvs"`), so the pattern carries
straight on. The tunnel floor was also brighter, because the corridor's uses the default colour (0.7) and the new one didn't.

> **Lesson:** look for the narrow place. Inside and outside only meet at one rectangle, so almost every question about light or
> rays passing between them can be answered by looking at that rectangle.

### 8. Bounced light (20 Dec 2026)

**Before:** light that had bounced round the room was a guess, the same faint grey everywhere (see 2).

**After:** it's worked out from the lamps, so the wood warms the ceiling, and the neon's pink carries on down the corridor
past where the sign itself reaches. F3 switches it.

**How:** once, at the start. Every wall indoors gets a coarse grid, a point every 20 units. Each point looks in 192 directions
and remembers which other points it sees. Then light is passed round between them four times, each surface handing on only its own
colour. That's 22,427 points and takes about 0.08 s on the desktop PC. While drawing, it's one blend between four grid points.

Light adds up, so each lamp has its own set of grids, including the ones that are off. Switching a lamp just adds the sets up again.
The ball and the box move, so they use the light that reaches their middles from six sides.

`world.json`: `"bounce": { "strength": 1.0, "ambient": 0.65 }`. `ambient` is how much of the old even light stays. It's there because the
long tunnel has no lamps: at 0.35 it was nearly black. Without a `"bounce"` line a world draws as it did before.

**Cost:** see FEATURE_COSTS.md. The first version cost 2 ms a frame, as what the ball and the box block was worked out twice, a pixel
at a time. Doing it once, 8 pixels at a time, paid for the whole feature.

**Checked:** with F3 off, nine views against the version before: at most 12 colour values differ, by 1/255. The AVX2 and plain versions look alike.

**What it leaves out:** the ball and box don't throw their colour on the walls, the sun doesn't bounce into the tunnel, and a lamp
that moved would need it all worked out again. (A block that's been pushed is taken care of: MATERIALS.md, 21.)

> **Lesson:** what never changes should only be worked out once, however slow the proper way is.

### 9. Auto-exposure like an eye (21 Dec 2026)

**Before:** the exposure followed the single brightest pixel, moving a tenth of the way to put it at white each
frame. One bright spot (a caustic, a lamp-lit white box, a sun glint) darkened everything else, and a very bright
pixel could push the exposure below zero for a frame, so the picture went nearly black and crept back. It was capped
at 2, so the dark corridor couldn't be lifted, and the outside, seen down the corridor, was no brighter than the walls.

**After:**

* **Meter the whole picture.** Every pixel's brightness (before exposure, shine included) is counted in a histogram
  of quarter stops, 80 counters per thread, added up at the end of the frame. The exposure puts the average, in
  stops, leaving out the darkest 2% and brightest 5%, at 0.36. A small bright thing is allowed to be bright.
* **But not a big one.** If that would take the brightest 10% of the picture past a quarter stop under white
  (a lit wall filling the view, as at the neon sign), the exposure comes down to keep it there.
* **Adapt smoothly.** The exposure moves towards that in stops, by time rather than by frames: two thirds of the
  way in 0.35 s when it has to darken, 0.9 s when it has to brighten. Its range is 1/32 to 2.8. Jumping outside
  with F1, or starting, sets it at once.
* **Roll off highlights.** Above 0.7, colours ease towards white (an exponential shoulder) instead of stopping dead,
  so a white box in lamplight keeps its shading. Matte surfaces fade to pink between 2.5 and 5 times white. F4
  turns the pink off. Shine (highlights, glows) and the sky never go pink.
* **Daylight is brighter than lamps.** `"sky": { "daylight": 4 }` in world.json makes the sun and sky four times
  brighter. Outdoors the exposure drops to match, so it looks the same, but from the dark corridor the outside now
  glows, as it does to an eye.

**Results** (exposure the views settle on; same speed, within 0.3 ms, in all 12 test views):

| View | Before | After |
|---|---|---|
| Start (the room) | 1.12 | 1.10 |
| Neon sign | 1.69 | 1.68 |
| Corridor | 2.00 (at the cap) | 2.68 |
| Outside | 0.58 | 0.42 (with daylight x4; 1.69 with x1) |
| Tank, close | 0.58 | 0.29 (1.17 with x1) |

Looking at the tank for 4 s the exposure moved by at most 0.001 stops from one frame to the next. Turning from the
corridor to the outside, it settles in about a second instead of jumping.

> **Lesson:** metering the brightest pixel is metering the noise. Meter the picture, and let the highlights roll off.

### 10. A Cornell box (21 Dec 2026)

A demo room, after the classic test scene. Facing the neon sign, a doorway at the right-hand end of that hall leads
down a short passage into it (x -400 to 100, z -1400 to -1900). The left wall is red, the right green, the rest white
and matte, and its only light is one warm-white glowing panel in the ceiling (`"material": "glow panel"`: emit 1,
cast 1.8, reach 460). On the floor are a tall block and a short one, each turned a little, built from five flat panels
each. The light bounced off the coloured walls (change 8) tints the white floor and the sides of the blocks near them.
The neon wall is 120 shorter for the doorway; its stone and the sign stay where they were.

It started as a grey room with red, green, blue and white panels and four shapes; the Cornell box replaced it the
same evening.

**Cost:** in the box, about 13 ms. Elsewhere its planes and its lamp still cost a little, because nothing yet knows
that a wall hides them: about 1 ms in the first room (22.2 to 23.3 ms) and 0.3 ms at the sign. The light's reach is
kept short so it doesn't reach the sign's hall through the wall, where its shadows would be worked out for nothing.

**Also:** a lamp with a reach is now skipped before any sums when every point being lit is out of its reach. Before,
only its distance from the whole wall was checked, so a floor or ceiling that runs the length of the hill never
skipped it. Pictures are unchanged.

**Next:** working out which rooms can be seen from which (through doorways) would take the hidden room's cost away.

### 11. Light balls with a reach (21 Dec 2026)

An ordinary lamp in world.json can be given `"reach"`. Its light fades to nothing there, all round (a glowing
panel's goes one way only), so points further off skip it before any sums. The sphere room's four lamps use 720.
Lamps with a reach are drawn as nearly white balls, tinted by their colour. See MATERIALS.md change 13.
