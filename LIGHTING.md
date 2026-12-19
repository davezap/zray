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
