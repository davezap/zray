# zray optimisation log

A running record of every performance change: what the old code did, why it was
slow, what changed, the general lesson behind it, and what it measured. Newest
entries go at the bottom of "Changes". Benchmarks are on Dave's laptop (Ryzen AI 7
PRO 350, 8 cores / 16 threads, 1280x720, step 1) unless noted.

---

## How we measure

You can't optimise what you don't measure, and gut feel about where the time goes is
usually wrong. Two tools were used:

* **A headless benchmark** (`C:\Claude\zt\perf\bench.cpp`). It calls `init_world()`
  and then `main_loop()` into a memory buffer, with no window, for N frames, and
  prints ms/frame plus a hash of the image. Removing the window and the 60 fps cap
  means we time only the ray tracer. The hash and the saved `out.ppm` let us prove
  an optimisation didn't change the picture.
* **Switching features off to see what they cost.** Rendering with shadows, lighting
  or textures off and comparing the times splits the frame into pieces. A profiler
  (callgrind) counted instructions, which unlike wall-clock time doesn't change with
  whatever else the machine is doing.

**What the first measurement showed** (1 light, 1 thread, original code):

| Part of the frame | Share |
|---|---|
| Finding what each camera ray hits ("primary visibility") | ~60% |
| Lighting maths | ~10% |
| Shadow rays | ~30% |

With all 10 lights on, shadow rays rise to about 70%. Anti-aliasing multiplies
everything by about 5. Before this measurement, the natural guess was "shadows are
the slow part", but with the default single light it was actually the primary hit
loop.

> **Lesson:** build a repeatable benchmark first, check the image is unchanged after
> every change, and let the numbers choose what to work on.

---

## Changes

### 1. Cull back-facing planes once per frame, not once per pixel

**Before:** `trace()` looped over every object in `g_objects_in_view` for every
pixel. For a plane it computed `D = r·n` and threw the plane away if `D <= 0`. The
comment on `g_objects_in_view` says "back-face culled", but nothing culled it yet.

**Why that's wasteful:** every camera ray starts at the same point, the focal point
`fp`. A ray can only hit the front of a plane if `(s - fp)·n > 0`, which depends
only on the plane and the camera and is the same for all 921,600 pixels. So the
answer was being worked out a million times when once would do.

**After:** `build_opt_lists()` runs once per frame after the camera moves. It puts
camera-facing planes in `g_view_planes` and spheres in `g_view_spheres`. `trace()`
loops over those lists, so about half the planes are never touched per pixel. Two
separate lists also take the `pType` branch out of the inner loop.

> **Lesson:** look for values that are the same for every pixel (or every ray from a
> light) and hoist them out to once per frame. This is "loop-invariant code motion"
> done by hand, at a level the compiler can't see.

### 2. Do the expensive hit maths only for the nearest hit

**Before:** for every object a ray hit, `trace()` computed the full 3D intersection
point and the UV coordinates and stored them in `thread_local` globals, even though
most of those hits were then discarded because something nearer won. `InterSphere()`
was worse: for every candidate hit it ran `atan2`, `acos`, `cos` and `sin` (inside
`worldToLocal`) to get texture coordinates, and it re-normalised the ray direction,
which was already unit length.

**After:** the loop keeps only the distance `t`, the plane's two barycentric numbers
and a pointer to the winning object. The point `o + r*t` and the sphere's trig run
once, after the loop, for the winner. Two other small things in the same loop:

* **Early reject on distance:** the plane test computes `t*D` and skips the plane if
  it's further than the best hit so far (`tD >= R*D`). That avoids the cross product
  and two dot products for anything behind an already-found surface, and needs no
  divide.
* **The sphere test uses the "half-b" quadratic** (`b = r·L`, `disc = b² - c`). With a
  unit direction this drops the `a` term and several multiplies by 2 and 4.

> **Lesson:** in a "find the closest" search, keep the search state minimal and work
> out the expensive details only for the final winner. Also, note which values are
> already normalised, so you don't normalise them again.

### 3. Give each light its own list of possible shadow casters

**Before:** `trace_light()` tested every shadow-casting object for every light, and
began each call with `r.unitary()` and `r.length()` (a square root and a divide).
Only the sphere test needed those. The lighting code also called `cos_angle()`,
which computes two lengths, so two square roots, even though the plane normal `nu`
is already unit length.

**Why the culling works:** your plane shadow test only counts a hit when the ray
reaches the plane's front side (`D > 0`) between the light and the surface point.
For a fixed light position, whether that's even possible for a given plane depends
only on `(s - light)·nu`, which is the same for every pixel. So, as with change 1, it
can be decided once per frame per light.

**After:** `build_opt_lists()` also builds `g_light_shadowers[light]`, holding only
the planes that face that light, plus the spheres. The shading loop computes the
length of the light-to-point vector once and passes it in. Normals are dotted
directly, with no second square root. The plane test also checks `D1 <= D` instead
of dividing first, then divides only when it has to.

> **Lesson:** the same trick as change 1, applied to a different "eye": anything
> fixed for a given light (rather than the camera) can be decided once per frame per
> light.

### 4. Check the last blocker first (shadow coherence)

**Before:** every shadow ray searched the whole list from the start.

**Why:** neighbouring pixels are almost always shadowed by the same object. Once a
ray is found to be blocked, you can stop. The first object you try is the one most
likely to block.

**After:** `gtl_last_occluder[light]` (one per thread) remembers the object that last
blocked each light, and it's tested first. On a shadowed area this usually ends the
search after one test. Your `Light::LastPolyHit` field, commented "an optimization
that was not used", shows you had this idea back in 2002.

> **Lesson:** exploit coherence. Neighbouring pixels, rays and frames tend to give the
> same answer, so cache the last answer and try it first. A shadow test only needs to
> know *whether* something blocks the light, not which object is nearest, so it can
> stop at the first hit.

### 5. Dynamic tiles instead of one fixed block per thread

**Before:** the screen was cut into one rectangle per thread
(`find_largest_factors`), and the frame ended when the slowest thread finished.
Rectangles that are mostly sky or flat floor finish early, and those threads then
sit idle while the one with the spinning cube, the panda ball and lots of shadow
edges keeps working.

**After:** the screen is cut into 40×40-pixel tiles (32 × 18 = 576 of them). Each
thread repeatedly takes the next tile number from a shared `std::atomic<int>`
(`gatm_next_tile.fetch_add(1)`) until none are left. Fast threads simply do more
tiles, so all threads finish within about one tile of each other. Any thread count
now splits the work evenly, including odd ones like 9 or 13.

> **Lesson:** split parallel work into many small pieces that threads pull from a
> queue ("work stealing" or dynamic scheduling), rather than a few big fixed pieces.
> The cost is one atomic increment per tile, which is nothing next to 1,600 pixels.

**Caveat:** the resolution must divide by 40 (1280×720 and 1920×1080 do), or the
edge rows and columns won't render. Making the edge tiles partial would fix this.

### Result of changes 1–5

ms per frame at 1280×720, best of 3 (about ±10% noise):

| Lights | Threads | Before | After | Speed-up |
|---|---|---|---|---|
| 1 | 1 | 400.9 | 230.3 | 1.74× |
| 1 | 4 | 110.3 | 64.4 | 1.71× |
| 1 | 8 | 63.2 | 40.4 | 1.56× |
| 1 | 16 | 46.4 | 27.9 | 1.66× |
| 10 | 1 | 1331.8 | 793.5 | 1.68× |
| 10 | 4 | 318 | 170 | 1.86× |
| 10 | 8 | 204.5 | 116.9 | 1.75× |
| 10 | 16 | 169.8 | 81.6 | 2.08× |

The real app went from about 10 fps to 21–23 fps at 6 threads, and close to 30 fps at
9 threads. The image matches the original except for about 300 isolated pixels out
of 921,600. They sit on texture seams, where float rounding picks the neighbouring
texel.

Things that did **not** help much: turning on `-ffast-math` / AVX2 compiler flags
alone gave about 2%. The compiler can't vectorise this code as written, so it needs
the data-layout change in the plan below.

---

## Bugs found along the way

* **A missing texture shifted every texture after it.** In `load_world()`, when a
  texture fails to load, the slot counter isn't advanced, so every later texture
  moves down one index. The last one ends up empty (`bmWidth = 0`), and
  `get_pixel()`'s `x %= bmWidth` then crashes with divide-by-zero.
* **`long SurfaceTexture` isn't portable.** It's 32-bit on Windows but 64-bit on
  Linux and macOS, where the "no texture" value `-1` becomes 4294967295 and crashes.
  Use `int32_t`.
* `engine.cpp` uses `std::condition_variable` without `#include <condition_variable>`.
  MSVC tolerates that, but other compilers don't.
* `load_world()` disables every light except light 0. That looks like debugging code
  left in.
* Small ones: a leftover debug branch in the pixel loop (`if (Xr == 0 && Yr == 0)`),
  `render_area` is computed with the wrong brackets and never used, and some hot
  lines mix `float` and `double` constants (`2.0`, `0.0174533`).

---

## Planned next steps

Ranked by expected payoff. Each will get its own entry above when it's done.

1. **Overlap rendering with display.** Use two image buffers so the threads render
   frame N+1 while frame N is copied to the window and the overlay is drawn. Swap the
   four mutex/condition-variable handshakes per thread per frame for a lighter
   barrier. This is why the CPU sat at about 70%.
2. **Cheaper texture lookups.** Use power-of-two texture sizes with `& (w-1)`
   instead of `% w`, since integer divide is one of the slowest instructions. Or wrap
   u/v in float before converting.
3. **SIMD (AVX2 / AVX-512).** Store the objects as structure-of-arrays (all the `s.x`
   values together, and so on) and test 8 planes per instruction, or trace 8–16
   neighbouring rays at once. This is probably 2–4× more.
4. **Cache shadows from static lights ("light maps").** Whether a point on a static
   wall is shadowed from a static light doesn't depend on the camera. Store it per
   plane and only redo regions a moving object can affect.
5. **Per-tile object lists.** Work out which tiles each plane covers on screen, so
   each tile tests only what it can see.
6. **Adaptive anti-aliasing and adaptive quality.** Take extra samples only on edges.
   Render at a coarser step while the camera moves.
7. **A bounding-volume hierarchy (BVH).** A modest gain at 36 objects, but it's what
   lets the scene grow to thousands.

## Further reading

* Ingo Wald's PhD thesis, *Realtime Ray Tracing and Interactive Global Illumination*
  (2004). It covers how CPU real-time ray tracing was done, with SIMD packets and
  coherence.
* Intel Embree, an open-source CPU ray-tracing kernel library. Its source is a good
  reference for BVH and SIMD layouts.
* Haines & Greenberg, "The Light Buffer" (1986), on speeding up shadow rays.
* *Physically Based Rendering* (Pharr, Jakob, Humphreys), free online, for the
  maths in depth.
