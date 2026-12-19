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
