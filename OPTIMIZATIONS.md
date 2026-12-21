# zray optimisation log

A running record of every performance change: what the old code did, why it was
slow, what changed, the general lesson behind it, and what it measured. Newest
entries go at the bottom of "Changes". Benchmarks are on Dave's laptop (Ryzen AI 7
PRO 350, 8 cores / 16 threads, 1280x720, step 1) unless noted.

---

Highlights, bumps and reflections, and what they cost, are in [MATERIALS.md](MATERIALS.md).
Soft shadows are in [LIGHTING.md](LIGHTING.md). What every feature costs is in [FEATURE_COSTS.md](FEATURE_COSTS.md).
Other processors and systems: [PORTABILITY.md](PORTABILITY.md).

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

**Measured on the laptop** (ms/frame, best of 2×3 runs; "this change" is vs the previous step, "total" vs the original code):

| Lights | Threads | ms/frame | This change | Total |
|---|---|---|---|---|
| 1 | 1 | 314.0 | 1.26× | 1.26× |
| 1 | 8 | 50.2 | 1.26× | 1.26× |
| 1 | 16 | 38.4 | 1.16× | 1.16× |
| 10 | 1 | 1212.9 | 1.06× | 1.06× |
| 10 | 8 | 187.9 | 1.12× | 1.12× |
| 10 | 16 | 130.9 | 1.07× | 1.07× |

Image: identical to the original (same hash). About 1.25× with one light, where primary visibility dominates. Only 1.06–1.12× with 10 lights, because shadow rays are most of that frame and this change doesn't touch them.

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

**Measured on the laptop** (ms/frame, best of 2×3 runs; "this change" is vs the previous step, "total" vs the original code):

| Lights | Threads | ms/frame | This change | Total |
|---|---|---|---|---|
| 1 | 1 | 308.7 | 1.02× | 1.28× |
| 1 | 8 | 49.3 | 1.02× | 1.29× |
| 1 | 16 | 36.4 | 1.05× | 1.22× |
| 10 | 1 | 1190.9 | 1.02× | 1.08× |
| 10 | 8 | 191.5 | 0.98× | 1.10× |
| 10 | 16 | 131.5 | 1.00× | 1.06× |

Image: 288 pixels (1 light) / 395 pixels (10 lights) out of 921,600 now differ by more than 2/255, all on texture seams (u/v from `D2*invD` instead of `D2/D`). **Surprise:** only 2–5% faster, less than expected. Most per-pixel candidate hits are planes, and the old plane code was already fairly cheap. The sphere trig it removes only ran for the 2–3 spheres. With 10 lights it's within noise.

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

**Measured on the laptop** (ms/frame, best of 2×3 runs; "this change" is vs the previous step, "total" vs the original code):

| Lights | Threads | ms/frame | This change | Total |
|---|---|---|---|---|
| 1 | 1 | 244.1 | 1.26× | 1.62× |
| 1 | 8 | 39.3 | 1.25× | 1.61× |
| 1 | 16 | 27.4 | 1.33× | 1.63× |
| 10 | 1 | 760.1 | 1.57× | 1.69× |
| 10 | 8 | 124.1 | 1.54× | 1.70× |
| 10 | 16 | 78.1 | 1.68× | 1.79× |

Image: no further change from step 2. **The biggest single win**, 1.25–1.33× with one light and 1.5–1.7× with 10, where shadow rays dominate. Each light now tests about half the planes.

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

**Measured on the laptop** (ms/frame, best of 2×3 runs; "this change" is vs the previous step, "total" vs the original code):

| Lights | Threads | ms/frame | This change | Total |
|---|---|---|---|---|
| 1 | 1 | 248.6 | 0.98× | 1.59× |
| 1 | 8 | 41.1 | 0.95× | 1.54× |
| 1 | 16 | 26.8 | 1.02× | 1.66× |
| 10 | 1 | 707.5 | 1.07× | 1.81× |
| 10 | 8 | 112.7 | 1.10× | 1.87× |
| 10 | 16 | 78.1 | 1.00× | 1.79× |

Image: no further change (bit-identical to step 3). **Surprise:** with one light it does nothing measurable (0.95–1.02×, inside the noise), because there are few shadowed pixels and the lists are already short after change 3. It only pays with many lights at low thread counts (about 1.07–1.10× at 1 and 8 threads, 10 lights).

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

**Measured on the laptop** (ms/frame, best of 2×3 runs; "this change" is vs the previous step, "total" vs the original code):

| Lights | Threads | ms/frame | This change | Total |
|---|---|---|---|---|
| 1 | 1 | 246.3 | 1.01× | 1.61× |
| 1 | 8 | 35.2 | 1.17× | 1.80× |
| 1 | 16 | 22.9 | 1.17× | 1.95× |
| 10 | 1 | 690.7 | 1.02× | 1.86× |
| 10 | 8 | 94.3 | 1.19× | 2.23× |
| 10 | 16 | 72.6 | 1.08× | 1.92× |

Image: no further change (bit-identical). No effect on 1 thread (as expected, there's nothing to balance), and 1.08–1.19× at 8 and 16 threads, the load imbalance that fixed blocks had.

### Result of changes 1–5

ms per frame at 1280×720 (best of two passes of 3 runs each, the second pass in reverse order):

| Lights | Threads | Original | 1 | 1–2 | 1–3 | 1–4 | 1–5 | Total speed-up |
|---|---|---|---|---|---|---|---|---|
| 1 | 1 | 395.8 | 314.0 | 308.7 | 244.1 | 248.6 | 246.3 | 1.61× |
| 1 | 8 | 63.4 | 50.2 | 49.3 | 39.3 | 41.1 | 35.2 | 1.80× |
| 1 | 16 | 44.5 | 38.4 | 36.4 | 27.4 | 26.8 | 22.9 | 1.95× |
| 10 | 1 | 1283.3 | 1212.9 | 1190.9 | 760.1 | 707.5 | 690.7 | 1.86× |
| 10 | 8 | 210.5 | 187.9 | 191.5 | 124.1 | 112.7 | 94.3 | 2.23× |
| 10 | 16 | 139.7 | 130.9 | 131.5 | 78.1 | 78.1 | 72.6 | 1.92× |

**Noise:** the two passes agreed to within about 5% for most cells. The worst outlier was step 1 with 10 lights on 1 thread: 1378 ms in pass 1 and 1063 ms in pass 2. An interleaved recheck (step 1 and step 2 run alternately, 4 times each) gave 1213–1344 ms, so the table uses 1212.9. Treat single-thread figures as ±10% and any step that moves less than 5% as "no measurable change". The laptop was on mains power, Windows "Balanced" plan, and the zRay app was closed.

Where the time went, by change: **change 3 (per-light shadow lists) is the biggest single step**, then change 1 (camera back-face culling) with one light, and change 5 (tiles) at 8–16 threads. Changes 2 and 4 are small on this scene.

The real app went from about 10 fps to 21–23 fps at 6 threads, and close to 30 fps at
9 threads. The image matches the original except for about 300 isolated pixels out
of 921,600. They sit on texture seams, where float rounding picks the neighbouring
texel.

Things that did **not** help much: turning on `-ffast-math` / AVX2 compiler flags
alone gave about 2%. The compiler can't vectorise this code as written, so it needs
the data-layout change in the plan below.

### 6. Lighter start/finish signalling for the render threads

**Before:** every frame, each thread went through four mutex + condition-variable
handshakes (ready, wait-to-start, done, wait-to-stop), all on one shared mutex, and
`main_loop()` had matching waits.

**After:** two atomics. `main_loop()` bumps a frame counter and calls `notify_all()`;
threads sleep in `gatm_frame_gen.wait(last_seen)`. Each thread decrements a busy
counter when its tiles are done, and the last one out wakes `main_loop()`. C++20
`std::atomic::wait/notify` map to `WaitOnAddress` on Windows (a futex on Linux), so
there's no mutex at all. The thread-start code also got simpler, because with tiles a
thread no longer needs its own rectangle.

**Measured on the laptop** (ms/frame, best of the runs; "this change" = before / after):

| Lights | Threads | Before | After | This change |
|---|---|---|---|---|
| 1 | 1 | 247.5 | 246.0 | 1.01× |
| 1 | 8 | 34.7 | 35.1 | 0.99× |
| 1 | 16 | 24.7 | 23.8 | 1.04× |
| 10 | 1 | 696.3 | 705.9 | 0.99× |
| 10 | 8 | 100.6 | 99.9 | 1.01× |
| 10 | 16 | 75.9 | 72.5 | 1.05× |

Image: bit-identical. **No measurable change**: all within ±3%, which is noise. At about 25 ms per frame, a few microseconds of locking don't show. It's still worth having: it's less code, and change 7 builds on it.

> **Lesson:** synchronisation only costs something when it happens often. Four
> handshakes per frame is nothing; four per *tile* or per *pixel* would be. Measure
> before assuming locks are the problem.

### 7. Overlap rendering with display (double buffering)

**Before:** `SDL_AppIterate()` locked the window texture, the threads rendered
straight into it, and only after the whole frame was done did the main thread upload
it, draw the overlay text and present. During that upload/present, all the render
threads sat idle. That's part of why the CPU showed about 70% busy.

**After:** the threads render into one of two internal buffers. `main_loop()` now
(1) waits for the frame started on the *previous* call, (2) updates the scene, (3)
starts the next frame into the other buffer, and (4) copies the finished one into the
window texture and returns. Upload, overlay and present then happen while the threads
already work on the next frame. The scene is only changed while the threads are idle,
so no locking is needed. The cost is **one frame of extra latency**: what you see is
the frame before the one being rendered.

**Measured on the laptop:** the headless bench can't show this (it has no window),
and it stayed within noise (for example 16 threads, 1 light: 23.3 → 25.0 ms; 10
lights: 70.4 → 73.7 ms). Rendering into ordinary memory plus one 3.5 MB `memcpy`
costs roughly what rendering into the locked texture did. In the **real app** (1
light, overlay fps averaged over 2 s, two runs each, alternating builds):

| Threads | Before 6 | After 6 | After 7 | CPU before → after 7 |
|---|---|---|---|---|
| 6 | 20.0 fps | 18.6 fps | 19.5 fps | 36% → 37% |
| 9 | 28.0 fps | 29.0 fps | 30.0 fps | 54% → 56% |
| 16 | 37.5 fps | 38.6 fps | 41.2 fps | 84% → 93% |

So about +7% at 16 threads and nothing at 6. At 6 threads a frame takes about 50 ms
to render and the display work is only a few ms, so there's little to hide. The
faster the renderer gets, the more this one matters.

> **Lesson:** pipelining. If stage B (display) waits for stage A (render) and vice
> versa, run them on different frames at the same time. You trade one frame of
> latency for throughput. GPUs and game engines do this all the time.

### 8. Precompute everything that's fixed for the whole frame (three dot products per plane)

**Before:** the camera-ray plane test computed `sr = s - fp`, then `tD = sr·n`, then
a cross product `sr × r` and two dots with it. The shadow test computed
`sr = s - light`, `D1 = sr·nu`, a divide, a vector `disp`, and two more dots.

**Why that's wasteful:** for camera rays the origin is always `fp`, and for shadow
rays it's always the light. So `sr`, `tD` and `D1` are the same for every pixel in the
frame. The cross product can be moved off the ray too, using the scalar triple
product rule `a·(b×c) = c·(a×b)`:

* `D2 = dB·(sr × r) = r·(dB × sr)`, so precompute `P = dB × sr` once per plane per
  frame;
* `D3 = -dA·(sr × r) = r·(sr × dA)`, so precompute `Q = sr × dA`.

Now each camera ray against each plane is just `D = r·n`, `D2 = r·P`, `D3 = r·Q`
(three dot products) and some compares. For shadows, multiplying the u/v tests
through by `D` (which is > 0) removes the divide: `u*D = D1*(r·dAu) - D*(sr·dAu)`,
where everything except `r·dAu` is per-frame.

**After:** `build_opt_lists()` builds `ViewPlane {n, P, Q, tD}` and, per light,
`ShadowPlane {nu, dAu, dBu, D1, ka, kb, lenA, lenB}` records once per frame.

**Measured on the laptop** (ms/frame, best of the runs; "this change" = before / after):

| Lights | Threads | Before | After | This change |
|---|---|---|---|---|
| 1 | 1 | 224.1 | 189.4 | 1.18× |
| 1 | 8 | 35.8 | 27.8 | 1.29× |
| 1 | 16 | 23.6 | 20.2 | 1.17× |
| 10 | 1 | 606.4 | 515.3 | 1.18× |
| 10 | 8 | 101.1 | 83.2 | 1.22× |
| 10 | 16 | 71.0 | 58.5 | 1.21× |

Image: about 650 pixels (1 light) / 870 (10 lights) out of 921,600 change by more than 2/255, max 58, all on texture-repeat seams (see `perf\img\diff8-overlay-Lall.png`). `r·P` rounds slightly differently from `dB·(sr×r)`, so a few u/v values land in the neighbouring texel. "After" is the version with the fix below.

> **Lesson:** after hoisting obvious invariants (change 1), look again with algebra.
> Identities like the triple product can move work from the inner loop to the outer
> one even when it doesn't *look* invariant.

**Bug found while doing this (fixed in its own commit):** the "last blocker" cache
from change 4 still tested the cached plane with the *old* formula, while the list
used the new one. At shadow edges the two can disagree by one rounding step, and which
one got asked depended on which thread had rendered which tile before. So the image
changed slightly **from run to run** (two different hashes from the same exe, same
settings). The cache now stores an index into the light's list and tests it with the
same function, `shadow_plane_hit()`. The image is deterministic again, and it costs
nothing.

> **Lesson:** an optimisation that computes "the same thing" two ways must compute it
> *exactly* the same way, or results depend on timing. Check that the image hash is
> stable across thread counts and repeat runs, not only that it "looks right".

### 9. SIMD: test 8 planes at once (AVX2)

**Before:** one ray against one plane at a time, using 1 of the 8 float lanes of each
AVX register.

**After:** `build_opt_lists()` also stores the plane records as **structure of
arrays**: all the `n.x` values in one array, all the `n.y` in the next, and so on,
padded to a multiple of 8 with dummy planes whose normal is 0 (so `D = 0` fails the
`D > 0` test and they can never be hit). The inner loops then load 8 planes per
instruction and test them against one ray together:

* camera rays: compute `D`, `D2`, `D3` for 8 planes, build a mask of the lanes that
  hit and are nearer than the current best, then handle the (usually 0 or 1) set
  lanes;
* shadow rays: the same 8-wide test, then `movemask`. If any lane is set, the ray is
  blocked and the function returns at once (any-hit).

The arithmetic is the same as the scalar code, op for op (multiply then add, no fused
multiply-add, lanes taken in list order), so the image is **bit-identical** to
change 8. The project now compiles x64 with `/arch:AVX2`. Without AVX2 it falls back
to the scalar loops. An AVX-512 (16-wide) version is in the same code, and you get it
by compiling with `/arch:AVX512`.

**Measured on the laptop** (ms/frame, best of the runs; "this change" = before / after):

| Lights | Threads | Before | After | This change |
|---|---|---|---|---|
| 1 | 1 | 189.4 | 147.5 | 1.28× |
| 1 | 8 | 27.8 | 21.9 | 1.27× |
| 1 | 16 | 20.2 | 14.5 | 1.39× |
| 10 | 1 | 515.3 | 347.0 | 1.49× |
| 10 | 8 | 83.2 | 56.7 | 1.47× |
| 10 | 16 | 58.5 | 39.9 | 1.47× |

Image: bit-identical to change 8. Of the 1.3–1.5×, the `/arch:AVX2` flag on its own (the scalar code recompiled) gives about 1.05–1.09×: 189.4 → 173.3, 20.2 → 18.2, 515 → 476, 58.5 → 55.9. The rest is the SIMD loops.

**Surprise: AVX-512 is slower here.** 16-wide: 1 light 14.8 ms, 10 lights 44.4 ms at 16 threads, versus 14.5 and 39.9 for AVX2. Each list holds only about 17–20 planes, so 16-wide blocks are mostly padding (2 blocks = 32 lanes for 17 planes, versus 3×8 = 24), and the early-out after the first block is less likely to save work. Mobile Zen 5 also runs many 512-bit operations as two 256-bit halves. AVX-512 would pay with longer lists, or with 16 *rays* per instruction.

> **Lesson:** SIMD needs the *data* laid out for it. "Structure of arrays" puts the
> same field of 8 objects next to each other so one load fills a register. Wider isn't
> automatically faster: match the vector width to how much work there really is. The
> other common layout, 8 neighbouring *rays* against one plane ("packets"), wasn't
> tried yet. It suits longer object lists and primary rays, which are coherent.

### 10. Cached shadows for static lights ("shadow masks")

**Before:** every shadow ray was traced live, every frame, even though for a light
that doesn't move and a wall that doesn't move the answer never changes.

**After:** for each static light and static plane, a 1-bit-per-cell mask over the
plane's own u/v grid (one cell per 2 × 2 world units) records "lit or shadowed by the
things that don't move". It's baked on first use by whichever render thread needs it
(other threads trace live until it's ready) and thrown away if the light moves. At
shade time:

* the cell under the point gives the static answer;
* each cell also has an **edge bit** (set if any of its 8 neighbours disagrees). Edge
  cells get a live trace against the static casters, so shadow edges stay exact;
* moving casters (the spinning box and the panda ball) are always traced live,
  behind a cheap reject: if the light-to-point segment misses a bounding sphere around
  all of them, they're skipped;
* light 0 rides on the camera, so it is never cached. Neither are moving receivers
  (box faces) or spheres.

Press **C** in the app to switch the cache on and off.

**Measured on the laptop** (ms/frame; "before" = change 9):

| Lights | Threads | Before | After | This change |
|---|---|---|---|---|
| 1 | 1 | 147.5 | 148.6 | 0.99× |
| 1 | 8 | 21.9 | 22.2 | 0.99× |
| 1 | 16 | 14.5 | 14.2 | 1.02× |
| 10 | 1 | 347.0 | 336.7 | 1.03× |
| 10 | 8 | 56.7 | 54.3 | 1.04× |
| 10 | 16 | 39.9 | 35.6 | 1.12× |

With the default single light there is nothing to cache (light 0 moves with the
camera). With 10 lights it's 1.1–1.2×: a separate A/B run with the cache toggled in
the same exe gave 47 → 38 ms at 16 threads. Masks for all 9 static lights take
13.8 M cells = **1.6 MB** and about **0.5–1 s of CPU** to bake (once, spread over the
threads). Image: 75 pixels differ from live tracing, max 48. They sit along the joint
between the left wall and the ceiling, where a shadow sliver thinner than a cell runs
right along the plane edge and falls between cell centres. That is the trade-off of
any cached shadow. Cell size didn't change the result (1, 2 and 4 units gave the same
image) or the speed much, so 2 units is the default.

**The first version didn't help at all**, which is the most useful part of this
entry. After change 9 a live shadow test costs only about 27 ns. The first cache used
a byte per cell (52 MB, so lookups missed the CPU cache), read 4 cells per lookup,
and tested the box planes for every ray. It came out *slower* than tracing. What
fixed it: bits instead of bytes (8× smaller), one cell plus a precomputed edge bit
instead of 4 reads, and the bounding-sphere reject for moving casters. Even so, the
remaining shadow cost is mostly light 0 (always live), so the ceiling for this idea
in this scene is about 1.3×.

> **Lesson:** a cache only pays if a lookup is much cheaper than recomputing. After
> making the computation fast (SIMD), the cache's margin shrank from "obvious" to
> "marginal". Optimise the order of things with that in mind, and measure the cache
> against the *current* code, not the code you started with.

**A measuring trap found here:** baking about 1–4 s of CPU on all cores just before
the timed frames made the laptop drop its clocks for a few seconds afterwards (its
power budget was used up), so the cached build looked 20–30% *slower*. The benchmark
now accepts `WARMUP=<frames>` and `COOL=<ms>` (a pause before timing), and the
numbers above use `WARMUP=3 COOL=3000`.

### Result of changes 6–10

ms per frame at 1280×720, best of two passes (second pass in reverse order), 3 runs
each, `WARMUP=3 COOL=3000`. "After 1–7" is the starting point, because 6 and 7 don't
change the headless figure:

| Lights | Threads | Original | After 1–7 | +8 (with fix) | +9 AVX2 | +10 | Total speed-up |
|---|---|---|---|---|---|---|---|
| 1 | 1 | 395.8 | 224.1 | 189.4 | 147.5 | 148.6 | 2.66× |
| 1 | 8 | 63.4 | 35.8 | 27.8 | 21.9 | 22.2 | 2.86× |
| 1 | 16 | 44.5 | 23.6 | 20.2 | 14.5 | 14.2 | 3.13× |
| 10 | 1 | 1283.3 | 606.4 | 515.3 | 347.0 | 336.7 | 3.81× |
| 10 | 8 | 210.5 | 101.1 | 83.2 | 56.7 | 54.3 | 3.88× |
| 10 | 16 | 139.7 | 71.0 | 58.5 | 39.9 | 35.6 | 3.92× |

**Noise on this laptop.** Single-thread figures moved around a lot. The same exe gave
`step 8` at 117 ms in one pass and 187 ms in the next, and pinning it to different
cores gave 180–248 ms. The laptop's boost clock depends on its power and thermal state
(and on sleep/lock: the machine slept once mid-run). So every comparison above is A/B
*interleaved*: the builds alternate within the same pass, with a second pass in
reverse order. The 8- and 16-thread figures were steadier (about ±5%).

### 11. Make the room quicker (20 Dec 2026)

After the hill went in, the original room was the slowest place in the world. Eight changes, one commit each. A sampling
profiler (`perf/prof.cpp`) showed where the time went. "Saved" is against the step before, at 16 threads with fog.

| Change | Why it helps | Saved | Picture |
|---|---|---|---|
| The spinning box gets its own bounding sphere | One sphere round the box *and* the ball filled most of the room, so 94% of shadow rays tested both in full | room 7% | 467 pixels, at most 4/255 |
| Far-off textures read from smaller copies | Fewer waits for main memory | room 4% | distant bricks sparkle less |
| Light 8 pixels at a time | Each tile finds what its pixels hit, sorts them by wall, then lights each wall 8 pixels per instruction. Only awkward pixels (shadow edges, near the box or a ball) are done singly | room 18%, mirror 14% | identical |
| Fog at every 8th pixel | Gaps are halved, and a pixel is worked out only where its neighbours disagree by over 10% | room 6%, corridor 12% | at most 5/255 |
| Each tile tests only what it can see | If all four corners of a tile are on the wrong side of one edge of a wall, so is everything between them | room 8%, corridor and outside 15% | identical |
| Find texture colours early | The address is worked out 8 at a time and fetched while the lighting is done | room 8 to 10% | at most 1/255 |
| What's in the mirror, a tile at a time | The same lighting and fog code, on the mirror's own picture | mirror 12% | at most 2/255 |
| The floor seen in the mirror, at every 2nd pixel | As for the floor seen directly | mirror 6% | 825 pixels differ by over 8/255, all in faint reflections |

Start against finish, measured alternately (ms per frame):

| | Room | Mirror | Corridor | Tunnel | Outside | Hillside |
|---|---|---|---|---|---|---|
| Before, 16 threads | 61.8 | 74.0 | 40.8 | 42.4 | 40.9 | 50.7 |
| After | 39.9 (-35%) | 43.9 (-41%) | 28.5 (-30%) | 30.4 (-28%) | 31.1 (-24%) | 44.0 (-13%) |
| Before, no fog | 50.0 | 53.2 | 30.6 | 32.5 | 32.3 | |
| After, no fog | 30.2 (-39%) | 30.9 (-42%) | 21.9 (-29%) | 23.8 (-27%) | 26.4 (-18%) | |
| Before, 1 thread | 564 | 654 | | | 378 | |
| After, 1 thread | 340 | 348 | | | 305 | |

The laptop was warm by the end, so compare within a column, not with older tables. The 1-thread row is a single pass.

On a processor without AVX2 (checked when zray starts) mirrors are still worked out pixel by pixel, so the picture there
can differ from the AVX2 one by the amounts in the last two rows.

> **Lesson:** when no line of code stands out any more, change the order of the work. Finding everything first, then
> lighting it wall by wall, is what let one instruction do 8 pixels' sums.

### 12. Use every thread the processor has (20 Dec 2026)

**Before:** zray always started with 6 render threads, left over from benchmarking. Anything above that had to be added
by hand with M, so a bigger processor sat mostly idle.

**After:** `init_world()` asks `std::thread::hardware_concurrency()` how many threads the processor can run and starts
that many. If it can't tell, it's 6 as before. N and M still change it. Debug builds still start with 1.

Measured on Dave's desktop PC, **not the laptop**: Ryzen 9 3900X, 12 cores / 24 threads, 1280x720, starting view with
everything on, no window, best of 4 passes of 60 frames:

| Threads | ms/frame | fps | Against 6 |
|---|---|---|---|
| 6 (old start) | 75.5 | 13.2 | |
| 12 | 40.1 | 24.9 | 1.9x |
| 16 | 30.2 | 33.1 | 2.5x |
| 20 | 24.9 | 40.2 | 3.0x |
| 23 | 23.3 | 42.9 | 3.2x |
| 24 (new start) | 22.4 | 44.6 | 3.4x |

In the real window Dave saw 18 fps at 6 threads and 43 at 24. Leaving one thread free for the main thread (23) was no
faster, so it uses them all.

> **Lesson:** ask the machine, don't assume. The tiles (change 5) already let any number of threads share the work, so
> the only thing holding this processor back was a constant.

### 13. Reflections a tile at a time (20 Dec 2026)

**The problem.** Reflections were the biggest part of the starting view (about 9 of 24.8 ms). The flat mirrors were already
done a tile at a time, so their light was worked out 8 pixels at once and their fog blended, but three things still
traced, lit and fogged every reflected ray on its own: the polished floor, the panda ball and the glass ball.

**The change.**

* `see_in()` is the mirror code made general: find everything a tile's rays hit, light it wall by wall, then fog it.
* `shiny_layer()` uses it for faint flat reflections, still at half detail.
* `ball_layer()` uses it for balls: what they reflect and, for glass, what's behind them.

**Result**, ms per frame, desktop PC, 24 threads, best of 3, run twice in turn with the version before:

| View | Before | After |
|---|---|---|
| Start | 24.8 | 22.2 |
| Vending machine and glass ball | 28.6 | 23.0 |
| Hall | 17.0 | 16.5 |
| Neon sign | 18.7 | 18.0 |
| Junction | 18.7 | 17.8 |
| Neon sign, from the side | 20.8 | 20.5 |
| Mirror | 25.8 | 25.9 |
| Outside | 17.1 | 17.2 |
| Neon sign, close | 18.9 | 19.1 |

The last three are no faster: there's little of the floor or the balls in them.

**The picture.** Seven of the nine views are the same as before, apart from 5 pixels outside. The other two differ only
inside the balls (pixels off by more than 8 of 255: 187 in the start view, 950 by the machine). Most of that is the
floor's faint reflection, when seen in a ball, now being at half detail as well: with full detail (F) it falls to 21 and
93. What causes those last few hasn't been tracked down.

**Looked at and left alone:** the part of a frame that only one core works on is about half a millisecond (0.15 setting
up, 0.35 copying to the screen), so there's nothing to win there.

### 14. Cheaper fog blending (21 Dec 2026)

**The problem.** Fog is worked out exactly for only about 1 pixel in 27 and blended in between, yet turning it off saved
about 5 ms. Cycle counters round each step showed the fog maths was the smaller part. Most of the time went on blending,
and on putting the fog onto each pixel. Per frame, one thread, start view:

| Step | Before | After |
|---|---|---|
| Blending, including the exact pixels | 25.3 ms | 12.6 ms |
| Putting the fog on each pixel | 26.9 ms | 20.6 ms |

**The change.**

* Blending: most 8 by 8 blocks show one thing all over, and their corners agree. Those are now blended in one go, which
  gives the same as halving the gaps three times. Only the other blocks go through the gap halving.
* Putting it on: first work out which part of each ray is in the mist, then a short path for the pixels that see only
  mist, which is nearly all of them indoors. Splitting the loop in two was most of the gain here.

**Tried and dropped:** a quicker `exp()` (no gain), and flushing tiny numbers to zero (no gain).

**The picture** is the same: no pixel in the nine views is off by more than 1 of 255.

**Result:** about 19 ms less per frame on one thread, 7% of the start view. That should be about 1 ms with all 24
threads, but the PC was busy with other programs during the comparison, and both versions wandered by 1 to 2 ms between
runs, so it couldn't be confirmed there.

### Cache check (21 Dec 2026, no change made)

Looked for places where the processor waits on memory. Ryzen 9 3900X: each core has 512 KB of level-2 cache, shared by its
two threads.

* **Tile size.** Each pixel of a tile carries about 230 bytes while it's worked on (`FogPixel` 80, `EyeHit` 56, `Lit`
  96), so a 40 by 40 tile is about 370 KB. Timed with tiles of 16, 20, 40 and 80, twice each, all threads (ms):

  | Tile | Start | Machine | Hall | Outside |
  |---|---|---|---|---|
  | 16 | 22.3 | 22.0 | 16.7 | 18.0 |
  | 20 | 22.2 | 21.8 | 16.4 | 17.8 |
  | 40 | 21.5 | 22.0 | 15.9 | 17.5 |
  | 80 | 22.9 | 25.0 | 17.3 | 19.0 |

  80 (1.5 MB a tile) is clearly slower: that's the cache running out. Smaller tiles aren't faster, because each tile has
  work of its own (which walls and shadows it can see), so 40 stays.
* **Sharing between threads.** The only things all threads write are the tile counter (once per tile), the brightest
  pixel (once per thread per frame) and the screen. Neighbouring tiles share a cache line of the screen at some edges,
  but each tile writes its pixels once, at the end. Nothing here is worth changing.
* **Scene data.** The 101 objects are 19 KB, and the plane tests use packed copies (8 at a time). Textures are read from a
  copy sized to the pixel, with the next texel fetched ahead. Bumps are 4 bytes a texel, and shadow masks are 1 bit a
  cell. All of that already fits the cache well.
* **Memory, not speed:** the textures took 290 MB, because each picture was kept twice at full size (once as loaded, once
  as the first of its smaller copies). Fixed in change 15.

### 15. Each picture in memory once (21 Dec 2026)

Each texture used to be in memory up to three times at full size: SDL's copy as loaded (never let go), the first of
its smaller copies, and the whole texture again in the cache that saves reloading when the world changes.

* The full-size picture is now just the first of the smaller copies (`colour_mips[0]`). SDL's copy is let go once it's
  copied in. `pixels()` gives the full-size picture where it's still wanted (the balls, and working out bumps).
* The world and the cache share one copy of each texture (`std::shared_ptr`).

| | Before | After |
|---|---|---|
| Memory in use, start view | 540 MB | 277 MB |
| Frame time, nine views | same to 0.2 ms either way | |
| Pictures | | identical, every pixel |

Missing pictures still get their stand-ins, and the plain (non-SIMD) build gives the same pictures.

### 16. Rooms behind walls, and balls among balls (21 Dec 2026)

**Rooms.** world.json may now list walled rooms: a box, and which rooms can be seen from inside it through doorways.
Anything wholly inside a room's box belongs to it. While the eye is in a room that can't see it, it's left out of
the frame: not drawn, no shadows, nothing reflected, and its lamps are off. Lamps outside every room count as
"elsewhere", so the first room's lamps are off in the sphere room too: they were lighting it through the walls,
and every point tested every wall for their shadows.

| view | before | after |
|---|---|---|
| first room, with the sphere room built | 28.1 ms | 22.6 ms |
| sphere room, looking north | 74.5 ms | 59.7 ms |

**Balls among balls.** In a room of 18 balls, every point on every ball tested all 18 for each lamp's shadow. Now
each still ball gets, per lamp, its own short list: only the balls touching the tube from the lamp to it. Balls
further from a lamp than its reach are left out of its lists altogether.

| view | before | after |
|---|---|---|
| sphere room, looking north | 59.7 ms | 53.4 ms |
| sphere room, across | 40.0 ms | 36.7 ms |

Then two of the six light balls went, which took those to 40 and 27 ms.

**Tried, no gain:** hard shadows for points only seen in reflections. It saved nothing measurable, so it was taken out.

### How to reproduce

Each change is its own commit on branch `perf/prototype` (`git log --oneline`):

| Commit message | Step |
|---|---|
| `perf: baseline housekeeping ...` | original code (plus a missing `#include`) and this file |
| `perf: cull back-facing planes once per frame ...` | change 1 |
| `perf: defer hit point/UV/sphere trig to nearest hit ...` | change 2 |
| `perf: per-light shadow-caster lists ...` | change 3 |
| `perf: last-occluder cache per light ...` | change 4 |
| `perf: dynamic 40x40 tiles via atomic counter` | change 5 |
| `perf: replace mutex/condvar frame handshakes ...` | change 6 |
| `fix: overlay fps counter ...` | overlay fps shows a real 2 s average |
| `perf: double-buffer frames ...` | change 7 |
| `perf: precompute per-plane, per-frame constants ...` | change 8 |
| `fix: last-occluder cache uses the same plane test ...` | fix for change 8 |
| `perf: SIMD plane tests ...` | change 9 (and `/arch:AVX2` in the project) |
| `perf: cached shadow masks ...` | change 10 |

The benchmark scripts are in `C:\Claude\zt\perf`:

```powershell
git checkout <commit>                                    # in zray\
..\perf\build-bench.ps1 -Out bench-stepN.exe -Arch AVX2  # builds bench.cpp + engine.cpp, Release flags (+ /arch:AVX2 from change 9 on)
..\perf\run-bench.ps1 -Exe bench-stepN.exe -Tag stepN -Threads 1,8,16   # 1 light and ALL=1, best of 3, 30 frames
python ..\perf\imgdiff.py ..\perf\img\step0-L1-T1.ppm ..\perf\img\stepN-L1-T1.ppm   # pixels differing > 2/255
```

Results land in `perf\results-<tag>.csv` and the frames in `perf\img\`. Close the zRay app first, and run on mains power
with the lid open. Bench environment switches: `ALL=1` (all 10 lights), `NOSHADOW`, `NOLIGHT`, `NOTEX`, `AA`, and from
change 10 `NOCACHE`, `TEXEL=<units>`, `WARMUP=<frames>`, `COOL=<ms>`. `perf\app-measure.ps1 -Exe <app.exe> -Tag t
-Threads 16` runs the real app, presses M/N to set the thread count, measures CPU and saves a window grab
(the overlay shows the fps).

---

## Bugs found along the way

* **A missing texture shifted every texture after it.** In `load_world()`, when a
  texture fails to load, the slot counter isn't advanced, so every later texture
  moves down one index. The last one ends up empty (`bmWidth = 0`), and
  `get_pixel()`'s `x %= bmWidth` then crashes with divide-by-zero. **Fixed:** every name now gets its slot, and a
  plain pattern is drawn for any picture that isn't there (`stand_in_texture()`), so zray runs without the textures.
  No effect on the picture or the frame time when they're all there: it happens once, at the start.
* **`long SurfaceTexture` isn't portable.** It's 32-bit on Windows but 64-bit on
  Linux and macOS, where the "no texture" value `-1` becomes 4294967295 and crashes.
  Use `int32_t`.
* `engine.cpp` uses `std::condition_variable` without `#include <condition_variable>`.
  MSVC tolerates that, but other compilers don't.
* `load_world()` disables every light except light 0. That looks like debugging code
  left in.
* **The overlay fps was wrong.** Its "low-pass filter" mixed milliseconds with
  milliseconds × 100, so it really showed `1000 / (0.95 × the last frame's time)`. That
  jumps around and reads about 5% high. It's now a 2-second average.
* **Shadow edges could change from run to run** after change 8 (see that entry). Now
  fixed. The image hash is now the same for every thread count and every run.
* **Double-clicking the program crashed it.** Windows starts it in its own folder, `x64\Release`, where there's no
  `world.json`, and an empty world was read as if it were a real one. zray now looks in the folders above the program
  too, and says so if it can't find the file. No effect on frame time: it happens once, at the start.
* Small ones: a leftover debug branch in the pixel loop (`if (Xr == 0 && Yr == 0)`),
  `render_area` is computed with the wrong brackets and never used, and some hot
  lines mix `float` and `double` constants (`2.0`, `0.0174533`).

---

## Planned next steps

Done so far from the original plan: overlap render/display (changes 6–7), SIMD
(change 9), cached shadows (change 10). Still open, roughly by expected payoff now:

1. **Cheaper lighting and texturing.** Mostly done in change 11. With shadows cheap, `NOSHADOW` (21 ms) versus
   `NOLIGHT` (13 ms) at 10 lights / 16 threads shows the per-light maths (a square
   root and a divide per light per pixel, spot-cone maths) and texture lookups are now
   a big share. Precompute per-light constants and use `1/len` once. Use power-of-two
   textures with `& (w-1)` instead of `% w`.
2. **Ray packets.** Trace 8 neighbouring camera rays against one plane per
   instruction. Camera rays are very coherent, and this also suits AVX-512.
3. **Per-tile object lists.** Done in change 11. Work out which tiles each plane covers on screen, so
   each tile tests only the planes it can see.
4. **Adaptive anti-aliasing and adaptive quality.** Take extra samples only on edges.
   Render at a coarser step while the camera moves.
5. **A bounding-volume hierarchy (BVH).** Done for the hill's 104,352 triangles: see
   `LIGHTING.md`, entry 7. The walls and boxes still use the flat SIMD lists.
6. **Bake masks in the background** so turning a light on doesn't cause a short
   stall while its masks are built.

## Further reading

* Ingo Wald's PhD thesis, *Realtime Ray Tracing and Interactive Global Illumination*
  (2004). It covers how CPU real-time ray tracing was done, with SIMD packets and
  coherence.
* Intel Embree, an open-source CPU ray-tracing kernel library. Its source is a good
  reference for BVH and SIMD layouts.
* Haines & Greenberg, "The Light Buffer" (1986), on speeding up shadow rays.
* *Physically Based Rendering* (Pharr, Jakob, Humphreys), free online, for the
  maths in depth.
