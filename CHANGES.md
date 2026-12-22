# What changed in 2026

This is the guide to everything added to zray in December 2026: what it does, where it lives in the code, and how deep
the changes go. Each section links to the longer notes, which have the measurements and the mistakes.

The version before all this is the git tag `original`.

## The short answers

**Is it still on the CPU?** Yes, all of it. Every ray, shadow, reflection and pixel is worked out by the processor. The
finished frame is then handed to SDL as a plain picture, and the graphics card puts it in the window. It also draws the
text panel over the top. There are no shaders and no GPU code in the repo.

**Was it added on, or rebuilt?** Some of each:

| | |
|---|---|
| **Same as before** | The maths of a ray meeting a plane or a ball. Planes given by a corner and two edges. Lambert lighting, spot cones, auto-exposure, `world.json`, SDL, and your room. |
| **Rebuilt** | How the work is organised: what is worked out when, in what order, how it's laid out in memory, and how it's shared between threads. |
| **Added on** | Most of the things you can see: shine, bumps, soft shadows, fog, sky and so on. |

The rebuilt part is what made the rest affordable. You could still find your way round from the original: a ray goes
out, finds the nearest thing, asks each lamp if it can see that spot, and looks up the texture. But `engine.cpp` has gone
from about 1,200 lines to 3,500, and the order things happen in is different.

## The one idea behind most of the speed

> **Don't work out per pixel what you can work out per frame, or once at the start.**

At 1280x720 a frame is 921,600 pixels, each with several rays, each tested against dozens of objects. A sum moved from
the pixel to the frame is done once instead of millions of times. Nearly every speed-up here is a version of that:

| How often | What's worked out there now |
|---|---|
| Once, at the start | Fixed shadows, corner shading, the hill's search tree, smaller copies of the textures |
| Once a frame | Which planes face you, which objects could block each lamp, every sum that depends only on the plane and where the rays start |
| Once a tile (40x40 pixels) | Which of those planes this tile can see. Usually two or three |
| Once for 8 pixels | The lighting sums, 8 at a time in one instruction |
| Once a pixel | What's left |

## How a frame was drawn, and how it is now

**Before:** the screen was cut into one block per thread. For every pixel, `trace()` tested every plane with a cross
product, worked out the hit point for each candidate, then lit the nearest one. For each lamp, `trace_light()` tested
every object again. All the threads then waited while the frame was shown.

**Now:**

1. **Get ready** (`transform_camera`, `build_opt_lists`). Build the short lists and the per-frame constants.
2. **Hand out tiles** (`render_thread`). Each thread takes the next free 40x40 tile from a counter, so a thread with easy
   tiles just does more of them.
3. **Find everything first** (`start_tile`, `trace_eye`). Each pixel in the tile finds what it hits, and only makes a note.
4. **Then light it, wall by wall** (`light_tile`, `light_wide`). Pixels that hit the same wall are lit 8 at a time.
5. **Reflections and glass** (`shade`, `trace_reflection`, `mirror_layer`).
6. **Fog** for the whole tile (`fog_tile`), then exposure and out to the picture.

Meanwhile the main thread is showing the *previous* frame, so neither waits for the other.

Splitting step 3 from step 4 is the biggest change of all. One pixel at a time, neighbours hit different things and
nothing lines up. Once they're sorted by wall, 8 pixels need exactly the same sums.

## What was rebuilt

### Speed ([OPTIMIZATIONS.md](OPTIMIZATIONS.md))

| | Change | The idea |
|---|---|---|
| 1 | Skip planes facing away | Check once a frame, not once a pixel |
| 2 | Finish only the nearest hit | Compare distances first. Work out the texture position for the winner only |
| 3 | A shadow list for each lamp | Most objects can never come between a given lamp and anything |
| 4 | Try the last blocker first | The pixel next door is usually shadowed by the same thing |
| 5 | Tiles instead of blocks | No thread sits idle while another has the hard part |
| 6, 7 | Lighter signals, two frame buffers | Draw the next frame while showing this one |
| 8 | Sums that last a whole frame | All camera rays start at one point, so a plane test shrinks to three dot products |
| 9 | 8 planes in one instruction (AVX2) | Store all the x's together, all the y's together, and so on |
| 10 | Remembered shadows | A fixed lamp and a fixed wall always give the same shadow, so store it as a map of bits |
| 11 | 8 pixels at a time, and seven smaller ones | Find first, light after. See above |

Changes 1 to 10 were measured on the same scene as the original, with the same picture (16 threads, ms per frame):

| | Original | After 1 to 10 | |
|---|---|---|---|
| 1 light | 44.5 | 14.2 | 3.1 times faster |
| 10 lights | 139.7 | 35.6 | 3.9 times faster |

Then that speed was spent on looks, and change 11 won a good part of it back:

| With everything on | Before change 11 | After |
|---|---|---|
| Your room | 61.8 ms | 39.9 ms (about 25 fps) |
| Outside | 40.9 ms | 31.1 ms (about 32 fps) |

The laptop's speed drifts as it warms up, so compare along a row, not between the two tables.

**The processor is checked when zray starts.** If it has AVX2, the 8-at-a-time code runs. If not, or on ARM, plain loops
do the same job. It's one program either way. See [PORTABILITY.md](PORTABILITY.md).

### Rays that bounce ([MATERIALS.md](MATERIALS.md))

The original README said there was no recursion, so no reflection or refraction. Now `shade()` can call
`trace_reflection()`, which can call `shade()` again, up to a limit (key V).

This needed a real change. The fast plane test only works for rays that all start at the eye, and a bounced ray starts
on a wall. The trick for flat mirrors is the **mirrored eye**: what you see in a mirror is exactly what you'd see from
the spot the same distance *behind* it. So all the rays bouncing off one mirror do share a starting point after all, and
the fast test works again.

### A new kind of object: the hill ([LIGHTING.md](LIGHTING.md), entry 7)

The hill is 104,352 triangles, far too many to test one by one. `terrain.h` puts them in a tree of boxes (a bounding
volume hierarchy, or BVH). If a ray misses a box, it skips everything in it. Your walls didn't need this. With about 40
planes, testing 8 at once is faster than walking a tree.

The tunnel mouth is the only way between inside and outside. One test against that rectangle tells an indoor ray
it can forget the hill and the sun.

## What was added on

| Feature | How it works, in a line | Keys |
|---|---|---|
| **Materials** | A `"materials"` table in `world.json`: shine, bumps, reflection, glass. Anything without one looks as it did | |
| **Highlights** | Brightest where the surface faces halfway between the lamp and you (Blinn-Phong) | G |
| **Bumps** | The wall stays flat, but the lighting tilts with a second texture. With no such texture, it's guessed from the colours | B |
| **Reflections** | See above. Faint ones are traced at every second pixel and blended | F6, V, F |
| **Glow** | A surface that shines by itself, with a short-range lamp in front so it lights what's near it | F2 |
| **Neon sign** | Round glass tubes on posts, worked out by the wall behind them, with shadows. At the end of the first corridor | F2 |
| **Bounced light** | Worked out once at the start, for each lamp, on a coarse grid over every wall indoors, and again for the rooms named in `world.json` when a block has been pushed there | F3 |
| **Soft shadows** | Not many rays. A formula for how much of the lamp's disc is hidden | F7 |
| **Ambient light and corner shading** | A faint light from all round, less in corners. Fixed surfaces are worked out at the start, moving things live | E, F4 |
| **Glass ball** | Bends the view through it, reflects more at the rim, and focuses a bright spot in its own shadow | U |
| **Fog and light shafts** | Usually done in many small steps. Here each shadow is a solid shape, and the light between two points on a ray has an exact formula | F5 |
| **Sky, sun and horizon** | Sky colour from how much air the light has crossed. The sun is a lamp 100,000 units away | , and . |
| **The hill, the tunnel and outside** | Your room is inside. Walk out through the long corridor, or jump | F1 |
| **Walls you can't walk through** | Seen from above you're a circle, and you're pushed straight out of what you touch, so you slide along it | |
| **Mouse look** | Click to look round. Movement no longer depends on the frame rate | click, Esc |
| **Settings panel** | Every key and what it's set to | Tab |

What each one costs in milliseconds is in [FEATURE_COSTS.md](FEATURE_COSTS.md). Shadows cost the most, then
reflections, then fog.

## If you only read four things in the code

1. `nearest_plane` in `engine.cpp`: your plane test, cut down to three dot products.
2. `light_wide`: ordinary lighting sums, written for 8 pixels at once.
3. `plane_cover` and `sphere_cover`: soft shadows with no extra rays.
4. `fog_light`: the fog formula.

## What it can't do

* **Where it takes short cuts:** soft shadows from two separate things are multiplied together, which is a guess. Fog
  and faint reflections are filled in between pixels. The notes say how far off each one is.
* **Highlights** don't get bigger with bigger lamps.
* **The mist in the tunnel** doesn't catch the sunlight coming in at the mouth.
* **Linux, Mac and ARM** haven't been tried. `CMakeLists.txt` is there for them.

## Building it on another computer

You need three things:

1. **The textures**, if you want the real ones. They aren't in the repo, except `grass.bmp`. Copy the `textures` folder from
   a computer that has it, and keep `grass.bmp`. Without them, plain patterns stand in.
2. **SDL3**, the development package for Visual C++ (`SDL3-devel-3.x.x-VC.zip`) from
   [the SDL releases page](https://github.com/libsdl-org/SDL/releases). These notes were made with 3.4.22.
3. **Visual Studio** with "Desktop development with C++".

Then, in the zray folder, with the path to wherever you unzipped SDL3:

```powershell
cmake -B build -DCMAKE_PREFIX_PATH=C:/Libs/SDL3-3.4.22
cmake --build build --config Release
copy C:\Libs\SDL3-3.4.22\lib\x64\SDL3.dll build\Release\
.\build\Release\zray.exe
```

Run it from the zray folder, so it finds `world.json` and `textures`. If `cmake` isn't found, use the "Developer
PowerShell" that comes with Visual Studio.

`Ray_2025.vcxproj` still works too. It's set up for Visual Studio 2022 and looks for SDL3 in `C:\Libs\SDL`.

The benchmark tools the notes mention (`C:\Claude\zt\perf`) aren't in the repo.

## Going back to the old one

```powershell
git checkout original
```

and `git checkout zray-2026` to come back. To see what changed in one file: `git diff original zray-2026 -- world.json`.
