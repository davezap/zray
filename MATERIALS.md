# zray materials

How surfaces got shine, relief and reflections, what each one costs, and what there is to learn from it.
The speed-up work is in [OPTIMIZATIONS.md](OPTIMIZATIONS.md), and a running table of costs in [FEATURE_COSTS.md](FEATURE_COSTS.md).

## Using them

Finishes live in `world.json`, so you can change the look without rebuilding. Restart the app to see a change.

```json
"materials": {
    "polished wood": { "specular": 0.25, "shininess": 40, "reflect": 0.2 }
},
```

An object picks one with `"material": "polished wood"`, or has its own inline: `"material": { "reflect": 0.5 }`.
A box can also have a `"front_material"`. No material means plain matte, as before.

| Field | Meaning | Default |
|---|---|---|
| `specular` | highlight strength | 0 |
| `shininess` | highlight size; higher is smaller and sharper | 32 |
| `bump` | surface relief; negative turns it inside out | 0 |
| `joints` | how deep to sink thin pale lines (mortar), when the relief is worked out from the colours | 0 |
| `reflect` | 0 = none, 1 = perfect mirror | 0 |
| `emit` | shines by itself, in its own colours | 0 |
| `cast` | how brightly it also lights what's in front of it (flat surfaces) | 0 |
| `reach` | how far that light goes | 300 |

Keys: **G** highlights, **B** bumps, **V** reflection bounces (0 to 8), **F** full-detail reflections, **F2** glowing things.

## What they cost

**Measured on the laptop** (ms/frame, 1280×720, best of 3 passes with the builds interleaved). Each column adds one feature:

| Lights | Threads | Matte | + highlights | + bumps | + reflections, 1 bounce | 2 bounces |
|---|---|---|---|---|---|---|
| 1 | 1 | 137.2 | 147.4 | 152.2 | 242.3 | 242.4 |
| 1 | 16 | 15.1 | 14.4 | 16.8 | 25.7 | 27.0 |
| 10 | 1 | 304.5 | 343.9 | 359.4 | 571.8 | 589.1 |
| 10 | 16 | 39.7 | 42.7 | 44.6 | 75.1 | 76.2 |

Runs vary by several percent, so small differences are noise (highlights didn't make the 1-light, 16-thread case
faster). Reflections are the expensive one: about 1.6 to 1.7×. With a feature's key off, the image is bit-identical
to the build before that feature.

## Changes

### 1. Materials in world.json

**Before:** a surface had a colour and a texture, and one way of responding to light.

**After:** a small `Material` struct on each object, filled from a named table. The defaults are zero, so the old
world renders bit-identically.

> **Lesson:** make "off" the default and check that it gives exactly the old image. Every later step can then be
> compared against a known-good picture.

### 2. Highlights (Blinn-Phong)

**Before:** brightness depended only on the angle between the surface and the light, so a surface looked the same
from everywhere.

**After:** a highlight that depends on where *you* are. Take the direction halfway between the light and the eye. The
closer the surface normal is to it, the brighter, raised to the power `shininess` to tighten the spot. It's added
after the texture, so highlights have the light's colour and not the surface's.

**The catch:** auto-exposure follows the brightest pixel, and anything above 1.0 is drawn pink. A highlight would
have darkened the whole room. So `shade()` returns two sums, matte colour and shine. Exposure follows only the matte
one, and shine clips to white.

> **Lesson:** a global effect such as auto-exposure can be upset by one bright pixel. Decide what it should react to.

### 3. Bumps (normal maps)

**Before:** the loader could read `_NRM_` textures, but nothing used them, and the decoding was wrong:
`(c - 255) / 127` gives -2..0 where it should give -1..1.

**After:** each texel stores which way the surface leans. That tilts the normal used for brightness. Shadow rays and
reflections still use the true flat surface, so outlines and shadows don't change. Normals are packed into 4 bytes
instead of 12, so more fit in the CPU cache.

None of the textures here has an `_NRM_` file, so the map is worked out from the colour texture (see change 5). If a
matching `_NRM_` file of the same size is put next to the `_COL_` one, it's used instead. That path is untested, and
assumes the OpenGL convention (green points up); if joints look inside out, flip the sign of green in `load_texture()`.

> **Lesson:** the eye reads shape from shading. Changing only the brightness is enough to make a flat wall look rough.

### 4. Reflections

**Before:** a ray stopped at the first thing it hit.

**After:** at a reflective surface, a second ray leaves at the mirror angle, `R = r - 2(r·n)n`, and what it sees is
mixed in. It's shaded by the same function as everything else, so reflections have shadows, highlights and bumps too,
up to the bounce limit.

**The catch:** the camera's fast path can't be used. Its list leaves out planes facing away from the *camera*, and its
constants (change 8 in OPTIMIZATIONS.md) assume rays start at the *camera*. A reflected ray starts on a surface, so
it has its own test over every plane, 8 at a time, with the per-origin maths put back in. The shadow code starts from
the lights, so it's reused as it is. The SIMD and scalar versions give bit-identical images from four camera positions.

**Why one bounce costs so much and the second so little:** the floor fills a large part of the screen, and every
floor pixel needs another trace plus all its shadow rays. The second bounce happens only where a reflection lands on
another reflective surface, which is rare in this room.

> **Lesson:** a fast path is fast because of what it assumes. Before reusing one, write down the assumptions and check
> that they still hold.

Ray tracers usually nudge a new ray off the surface so it doesn't hit the surface it just left. It isn't needed here:
planes can only be hit from the front, and a ray leaving a plane always heads away from that front.

### 5. Natural-looking stone (David spotted this one)

**Before:** height was simply brightness. This stone's mortar is paler than the stones, so the joints stuck out. The
first fix was to turn everything inside out with a negative `bump`. That sank the joints, but it also turned every
crack into a ridge and sank the pale orange stones. Far walls broke up into speckle.

**Why:** brightness means different things in different places. The tilt maths was right: a test with a bump on walls
facing six ways, lit from four sides each (`perf\bump-test.cpp`), passes all 192 checks. The guess at the height was wrong.

**After:** two separate rules.

* *Detail:* darker than its surroundings is deeper. Only compared with its surroundings, so a whole dark stone isn't
  lower than a pale one.
* *Joints:* thin pale lines are sunk. A "top hat" filter finds them: shrink the pale areas until thin ones vanish,
  grow them back, and see what's missing. It uses the darkest of red, green and blue, which tells grey mortar from
  orange stone.

For the speckle, the normal map now has half-size copies (*mipmaps*). Far away, one pixel covers many texels. Reading
one of them at random gives noise; reading a smaller copy gives their average.

**Measured on the laptop** (ms/frame, 2 bounces, best of 3, interleaved):

| Lights | Threads | Before | After |
|---|---|---|---|
| 1 | 1 | 247.0 | 265.3 |
| 1 | 16 | 28.1 | 29.1 |
| 10 | 1 | 585.1 | 604.3 |
| 10 | 16 | 77.9 | 79.5 |

> **Lesson:** height worked out from colour is a guess, and flipping the sign of a wrong guess gives a different wrong
> guess. A real normal map avoids all this.

### 6. Mirrors

Two mirrors face each other across the main room. Each is a plane with `"reflect": 0.92` one unit off the wall, on a
slightly larger brown plane for a frame. It's all in `world.json`; the only code change lets V go up to 8 bounces, so
you can see the mirrors inside each other.

* With only light 1 on, the mirrors look nearly black. That light shines forward from the viewer, so the sides of
  things that a mirror sees are unlit. Turn on light 6 for the left-hand one.
* When the bounces run out, a mirror shows its own colour. That colour is nearly black, so the tunnel fades out;
  a pale one ends in a white panel.

> **Lesson:** a mirror shows the light on the *far* side of things. A headlamp alone makes a poor mirror.

### 7. Cheaper reflections

**Where the time went:** at the starting view, with 1 light and 16 threads, one bounce added about 10.5 ms. Roughly a
third of that was finding what the ray hits. The rest was shading it: texture, lights and shadow rays.

**Mirrored eye.** Every camera ray that bounces off a flat mirror lies on a straight line from one point: your eye,
mirrored through the plane. So each reflective plane gets its own mirrored eye and its own once-per-frame constants,
as in change 8 of OPTIMIZATIONS.md, and reflections use the fast camera-ray test. The gain was only 1 to 4%, because
finding the hit was the smaller part. The picture is the same apart from a few texture-edge pixels (at most 367).

**Weight cutoff.** A reflection that would make up less than 5% of a pixel isn't traced, such as a reflection of a
reflection in the floor. About 2%, and no pixel changes by more than 11/255.

**Half detail for faint reflections.** For surfaces that reflect less than half the light, such as the floor, the
reflection is traced at every second pixel each way, and the pixels between take the average of their neighbours.
That happens only where the neighbours all show the same object; otherwise the pixel gets its own ray, so outlines stay
sharp. Textures in the floor's reflection come out slightly softer. Mirrors and the panda ball are still traced in
full. This is where nearly all the gain is, because it saves the shading as well. Press F to compare; with F on, the
picture is identical to the one before this step.

**Measured on the laptop** (ms/frame, 2 bounces, best of 3, interleaved). "Off" is no reflections at all:

| View | Lights | Threads | Before | After | Off |
|---|---|---|---|---|---|
| Start | 1 | 1 | 299.0 | 240.7 | 173.2 |
| Start | 1 | 16 | 28.7 | 24.2 | 18.7 |
| Start | 10 | 1 | 689.8 | 558.5 | 457.1 |
| Start | 10 | 16 | 78.0 | 65.5 | 51.4 |
| Facing a mirror | 1 | 1 | 265.3 | 250.5 | 187.3 |
| Facing a mirror | 1 | 16 | 26.3 | 24.9 | 18.2 |
| Facing a mirror | 10 | 1 | 606.7 | 604.5 | 395.5 |
| Facing a mirror | 10 | 16 | 71.6 | 70.5 | 45.1 |

So at the start view and 16 threads, the extra cost of reflections fell by nearly half. Facing a mirror it barely moved.

> **Lesson:** measure before optimising. The elegant trick sped up the part that was already cheap. Doing less work
> where nobody will notice beat doing the same work faster.

### 8. Things that glow (20 Dec 2026)

**Before:** a surface could only show light that fell on it. The lamp balls were a special case.

**After:** `emit` adds the surface's own colour on top, whatever light falls on it. It goes in with the highlights, after
auto-exposure, so something bright doesn't make the room go dark. It's in `shade()`, so mirrors show it too.

That alone lights nothing round it. `cast` adds a lamp 10 units in front of the panel, in the panel's average colour. It's
not like the other lamps in two ways: it shines one way, and it fades to exactly nothing at `reach`. The second is what
keeps it cheap, because walls, shadows and fog further off are skipped. The vending machine's front is the first to use it.

**What it's not:** the light comes from one soft lamp, not from every part of the panel, so a wide panel lights what's
right beside it less evenly than a real one would.

**Checked:** with F2 off, seven views were bit-identical to the build before. Costs are in
[FEATURE_COSTS.md](FEATURE_COSTS.md).

> **Lesson:** let things fade to exactly zero, not nearly zero. Then "too far to matter" is a fact you can test for, and
> skipping it changes nothing you can see.

### 9. A neon sign (20 Dec 2026)

"zRay" in neon, on the wall at the end of the first corridor. `neon.h` holds the drawing as a list of lines, and the
`"neon"` entry in `world.json` says where it hangs:

| Field | Meaning |
|---|---|
| `wall` | which object it's on, counting `"objects"` from 0. It must be a flat one (type 1) |
| `at` | where its middle is on that wall, 0 to 1 across and down |
| `width` | how wide, in units of world |
| `cast`, `reach` | how brightly and how far it lights what's near it |

It isn't an object. The wall is still one flat plane, so no ray has anything new to test. The picture is worked out once at
the start, from how far each texel is from the nearest tube: close in is glass, further out is a halo. The halo is
multiplied by the wall's own colour, so the stone shows in it. Two lamps, one blue and one pink, light the corridor.

**What it's not:** the tubes are flat on the wall. Close up and from the side they don't stick out. (Entry 10 fixed that.)

### 10. The neon sign in real glass (20 Dec 2026)

**Before:** the sign was a picture of light on a flat wall.

**After:** it's 60 or so round tubes standing off the wall on black posts, so they shift against the stone as you walk past,
cross in front of each other, and show from the side. With F2 off they're unlit milky glass.

**How:** the wall looks after them. They'd be slow as ordinary objects, because every ray and every shadow in the world
would have to ask about them. But a ray that hits a tube would nearly always have gone on to hit the wall just behind. So
only when a ray reaches that wall does `tube_at()` look back along its last few units. Looking along the ray turns it into a
point, and the question becomes how far that point is from each tube's middle line. A grid on the wall says which tubes are
close enough to ask about. The wall's reflections in the polished floor and in mirrors go through the same code.

The edges are smooth without anti-aliasing, because that distance also says how much of the pixel the tube covers.

**What it's not:** the tubes cast no shadows on the wall (entry 11 fixed that). A ray that passes a tube but then hits something other than
that wall misses it, which takes a view almost flat along the stone.

> **Lesson:** small detail close to a surface can belong to the surface. You pay for it only where it is.

### 11. Shadows of the neon tubes (20 Dec 2026)

**Before:** the tubes stood off the wall but left no shadow on it, so they seemed to float.

**After:** every room lamp that reaches the sign throws the tubes' shadow on the stone. It shows best close up and from the side.

**How:** standing on the wall and looking towards a lamp is the same question as looking from the eye towards the wall: is there a tube in
between? So `cast_shadow()` asks `tube_at()`, the code that draws the tubes. Neither the lamps nor the tubes move, so each lamp's shadow is
worked out once at the start and kept as a small picture. That takes 38 ms. While lighting the wall, each lamp's light is dimmed by
its own picture, so switching a lamp switches its shadow. The glass lets a fifth of the light through, the posts none.

The tubes are lit by the light at the wall behind them, so what the shadow takes away is remembered and given back to the tube in front.

**What it's not:** the tubes' own glow isn't blocked by the posts, and their shadow falls only on the wall they hang on.

> **Lesson:** "can the eye see it?" and "can the lamp see it?" are the same question, so one piece of code can answer both.

### 12. A water tank with caustics (21 Dec 2026)

An experiment: a glass tank of water on the lawn, outside the tunnel to the right of the start of the outside view.
It's object type 4 in `world.json` (`"s"` its lowest corner, `"e"` its size, `"level"` the height of the water,
`"texture"` its bottom).

**What it does:**

* The glass and the water bend light as they should (Snell's law, water 1.33), so the bottom looks raised and shifted
  through the side and the surface, and from below the surface you get total internal reflection: the underside of the
  water mirrors the bottom.
* Each surface reflects more at a glancing angle (Fresnel, by Schlick's formula), so the water's far side shows the sky.
* The water swallows red first, then green, so deep or long paths go blue-green, and it adds a faint glow of its own.
* The surface moves: six sine waves of different lengths, each at the speed deep-water waves of that length go.
* Caustics: each frame 65,536 sun rays go through the waves and land on the bottom, and the bottom is lit by how many
  landed at each spot. That's how real caustics come about, so the lines move and merge as the waves do. The work
  (6.3 ms) is done on a thread of its own for the next frame while this one is drawn. It stops when you are deep in the hill.

**How it's cheap:** the walls and surface are flat panels, as everything else is; the waves only tilt the surface,
as a bump map does. Glass is treated as thin (it moves a ray sideways by a few millimetres, too little to see).
Reflections fainter than 20% of a pixel aren't traced; the sky, or deep water if the ray is wet, stands in for them.
Light goes through the tank, so the panels throw no shadow; the bottom throws the tank's shadow.

**Cost** (one frame, 24 threads, Ryzen 9 3900X; best of three runs of 15 frames):

| View | Without tank | With tank |
|---|---|---|
| Outside view (tank at the edge) | 17.2 ms | 23.4 ms |
| In front of the tank | 20.2 ms | 43.7 ms |
| Close over the water | 21.8 ms | 57.5 ms |
| Low, looking up through the side | 18.2 ms | 68.9 ms |
| From above | 22.9 ms | 39.5 ms |
| From a corner | 20.5 ms | 32.6 ms |
| All indoor views | same | same, pixel for pixel |

Tracing no glass reflections at all saves about a quarter (low view 68 to 48 ms), but then the walls seen from inside
the water go black where they should mirror the bottom, so the 20% cut-off stays.

**A pillar in the water** (added the same day) shows the bending directly: seen through the surface or the glass,
the part under water is shifted from the part above it. Anything standing in a tank's water is found when the world
loads and lit like the bottom, through the waves and coloured by the depth of water above it. The water's colour on
the way to the eye is now taken over the distance to what the ray hits, not to the far side of the tank, so the
pillar isn't tinted as if it were at the back. Same speed (in front of the tank 43.7 ms before, 44.3 ms after).

**Sunk into the lawn** (later the same day): half the size each way (170 by 100), the same 90 high, with its lower
half below the ground. A flat piece of ground with a tank sunk into it is cut into four pieces round the hole when the
world loads, each keeping its part of the same picture, and the pit is lined with the same ground just outside the
glass. The pit's sides throw their shadow onto the bottom, as the ground would. Smaller on screen, so cheaper:
in front of it 25 ms, close over the water 41 ms.

**What it's not:** the waves don't move the surface up and down, only tilt it; the sun's light under water ignores
the glass walls; caustics are only on the bottom, not on the ground beside the tank or on the walls; nothing floats.

### 36. Balls on the hill, and glass you can bump into (22 Dec 2026)

Four things about what you push about outdoors (physics.h, and "Things you can push" in engine.cpp).

- **The ground.** Physics had no height, so a ball pushed at the hill went in under it. Outside, a ball now sits on the land
  and a block stands upright, dug in on the uphill side. A quick ball flies off the top of a bank and falls. Whether
  something is outside is remembered, and changes only at the tunnel mouth, as it does for you.
- **Slopes.** A ball is pulled down a slope as a rolling ball is (5/7 of the pull of a sliding one), and slowed by the grass
  and the air. Under about 6 degrees it doesn't start, and a slow one stops (`hold` in Land). One that's leaning on you, a
  wall or another ball goes to sleep as well, so its shadow is kept, and it rolls on once what held it has gone.
- **Glass and other things that stay put.** The tank's walls cast no shadow, and that had left them out of the walls. Balls
  weren't in the list at all; now every still one is, the planetarium's dome too. What's outside ignores the walls under
  the hill.
- **The glass ball outside** can be pushed and carried. world.json: "physics": { "balls": [ names ] } adds a ball by name, and
  it may be glass. Its shadow, with the bright spot, was always traced live, so it's right wherever it goes.

Indoors nothing has changed: `push_t` gives the same resting places to four decimals. `hill_t` dropped 390 balls all over
the land: all came to rest, in 37 seconds at most, and none was more than 0.9 into the ground.

Milliseconds a frame, two runs each, turn about, desktop. Physics itself is 0.13 ms with 19 balls rolling down the hill at once.

| | Before | Now |
|---|---|---|
| Outdoors | 23.1, 23.2 | 23.4, 23.3 |
| By the pool | 23.8, 23.7 | 24.2, 24.2 |
| The first room | 36.7, 37.2 | 37.5, 37.1 |
| The sphere room | 34.4, 33.4 | 34.1, 33.8 |

## Not done

* Mipmaps for the colour textures, which still shimmer a little far away.
* Normal maps on spheres: the panda ball ignores `bump`.
* Transparency and glass, blurry reflections, and stronger reflections at shallow angles (Fresnel).
* Cheaper mirrors. Change 7 mostly helps faint reflections; a mirror still needs a ray for every pixel.

## How to reproduce

From `zray\` in Git Bash, `bash ../perf/mat-bench.sh` runs the table above. It needs `bench-mat1.exe` to `bench-mat4.exe`,
built from the four `feat:` commits on branch `materials` with `build-bench.ps1 -Arch AVX2`. The bench switches are
`NOSPEC`, `NOBUMP`, `DEPTH=<bounces>` and `CAM=x,y,z,yaw,pitch`.

### 13. Metals, and a room of metal balls (21 Dec 2026)

A material can now say `"metal": 1`. What a metal reflects takes on its colour, so a gold ball shows the room in
gold, not white with a yellow tint. There are six: gold, silver, bronze, copper, aluminium and chrome. They differ in
colour, in how much they reflect (bronze 0.72 up to chrome 0.95) and in how tight their highlight is. Aluminium is the
odd one out: a dull satin metal, mid grey, reflecting only 0.15, with a broad soft sheen (shininess 14), so the room
has one matte metal among the mirror-bright ones.

They're shown in a new room: through a doorway at the far end of the Cornell box's right (green) wall, along a
short hall that turns right, into a room 1000 across and 400 high with dark walls, a pale satin floor, two tall mirrors and 18 metal balls of many
sizes. It's lit only by four glowing balls hanging in the air. These are ordinary lamps that may now be given a
`"reach"` like a glowing panel's: they fade to nothing there, so nothing beyond costs anything, and they're drawn
nearly white so they look like the light, not a cream ball.

**Cost:** looking across the room, 25 to 30 ms; close to the big gold ball with a mirror behind, 40 ms. Each light
ball costs about 6 ms there, which is why there are four and not six (six: 50 to 75 ms). See OPTIMIZATIONS.md
change 16 for what was done to get there.

**Made darker, the same evening.** The walls and ceiling are now nearly black, and so is the floor, except for a
grey disc 1000 across in the middle that all the balls stand on. From the doorway the room's edges can't be seen, so
it seems to go on. The disc is a picture made at start-up (`"made:disc"` in the textures list: a white disc on black,
with a soft edge), laid over the floor, so it costs nothing more than any textured floor.

The mist that fills the rest of the hill was lighting those dark walls grey, so a room may now have its own clear
air (`"fog": 0` in its entry in "rooms"); the sphere room and the corridor to it have. That also made it faster:

| view | before | after |
|---|---|---|
| across the room | 27 ms | 17.5 ms |
| looking north | 35 ms | 21 ms |
| from the doorway | 45 ms | 25 ms |

**Moved, the same evening.** The door is now at the far end of the Cornell box's right wall. A stone hall about as
long as the first one runs from it and turns right, and comes into the sphere room at one of its corners: the room
is turned 45 degrees, a square 900 across, and a strip of the grey floor runs from the doorway to the disc (now 900
across, touching all four walls). The two mirrors are on the far walls. The old doorway in the back wall is closed.
Coming in at the corner: 23 ms; standing on the disc: 25 ms.

**Cast aluminium.** The aluminium balls are now rough cast metal, covered in small pits. The pattern is a picture
made at start-up (`"made:pitted"`: pale mottled grey with dark round pits of many sizes, each with a slight lip, and
it tiles), and its relief comes from its colours as for any bumpy material. Relief now works on balls as well as flat
surfaces: round the ball is across the picture and pole to pole is down it. A bumpy ball's pattern also stays put;
other balls' patterns turn with the camera, as they always have. Cost: none measurable (31.2 to 31.4 ms close up).

Then matched to a photo of two cast aluminium pucks: fewer and shallower pits, a fine grain of flakes, a slightly
warmer grey and a broader, brighter sheen (specular 0.8, shininess 9, relief 1.0). Same speed.

### 14. A planetarium (21 Dec 2026)

Through a doorway in the sphere room's far west corner, a short stone hall leads into a sphere 1500 across, seen
from inside, showing the night sky: the Milky Way with dark dust lanes and a warm glowing core, pink and teal
nebulae, stars of many colours and brightnesses (thicker along the Milky Way), and spiral galaxies, one of them big.
A straight white walkway, as wide as the doorway, runs through the middle of it with a railing on each side, and the
sky goes on below it as well as above. At the far end is a door that goes nowhere yet. The walkway glows a little by
itself ("emit"), as there are no lamps; the railings show against the sky.

**How it's done (dome.h).** The dome isn't one of the world's objects. A ray that reaches it hits the inside of a
sphere (the far side, so from outside it's like the back of a one-sided wall), except where the doorway is. The sky
never changes, so it's worked out once at start-up (about 0.5 s, on all threads) into a cube of six 1024 x 1024
pictures, and a ray that hits the dome looks its direction up in that, blended between texels. Stars are drawn about a
texel wide so they stay round. It's only tested while its room can be seen (see rooms), takes no light, casts no
shadows, and the planetarium and its hall have clear air.

**Cost:** 6 to 8 ms on the walkway (mostly sky, which is just a look-up), 13 to 15 ms looking in from the sphere room.
The rest of the world is unchanged (first room 23 to 24 ms). The hill now reaches further west to cover it, which
makes start-up a little longer.

### 15. A geodesic dome over the planetarium (21 Dec 2026)

From outside, the planetarium now shows as a geodesic dome rising out of the hill: flat glassy panels on a pale
frame, each panel catching the sky at its own angle. Inside, nothing changes.

**How it's done (geodesic.h).** It's an ordinary ball to every ray, so it costs no more to hit than any other. Its
material ("geodesic": strut width) makes shading use the flat panel's normal instead of the ball's: the panels are an
icosahedron with each triangle cut into 64 (1280 panels). Which panel a point is in is looked up in a small cube of
guesses made at start-up (a few ms), then made exact by stepping to a neighbour while the point lies outside the
guess. Near a panel's edge is a strut: pale, and no reflection. The dome counts as outdoors even though its centre is
inside the hill, so the sun lights it, and from deep inside the hill it's skipped like everything else outside.

**Cost:** outside views 19 to 23 ms as before (it's one more ball, with one reflection); inside unchanged.

### 16. A video on the planetarium's dome (21 Dec 2026)

The dome can show a video, with its sound, as a big curved screen ahead as you walk in: 150 degrees across, its
middle 22 degrees above the walkway, with a soft edge fading into the stars round it. world.json names the file
("dome", "video": file, across, up, bright).

**How it's done (video.h, video.cpp).** FFmpeg decodes on a thread of its own (4 decoding threads at most, so the
renderer keeps the rest), a few frames ahead, scaled to at most 1920 wide. The sound goes to SDL, and its clock
paces the pictures. Once per frame the renderer takes the latest frame that's due, and every ray that hits the dome
inside the screen reads one pixel of it, so it costs about what the stars do. It loops. The sound is full in the
planetarium, quieter from the hall, and further off the video pauses, picture and all, so it costs nothing in the
rest of the world. Without FFmpeg, or without the file, the dome shows stars as before.

**Cost:** with a 1280 x 720 test clip, 8.8 to 10 ms on the walkway (stars only: 7 to 8 ms).

**Also:** the hall's ceiling now reaches the sphere room's doorway (the stars showed through a gap above it), and
the walkway is the same grey as the sphere room's path, with only a faint glow of its own.

**The video:** Hubble's "Flight Through the Orion Nebula" (STScI), 3840 x 1920 at 60 frames a second, 137 s, kept
in textures/ (not in the repository). It's a 360 degree video, so it's wrapped round the whole dome, its middle
straight ahead along the walkway, and you fly through the nebula as you walk. A 2:1 video is taken to be 360
degree; any other shape is shown as the curved screen. "start" (seconds) begins part way in. Decoding 4K at 60
frames a second takes about a third of 4 threads (3x faster than it plays, on its own). On the walkway 9 to 11 ms
a frame with it, 7 to 8 with stars.

### 17. A dark glass walkway (21 Dec 2026)

The planetarium's walkway is now dark tinted glass: you see the video through it, darkened to about a third, with
reflections of the railings, the door and the sky that grow stronger at a glance, and its two edges glow a faint
cyan so you can see where it ends.

**How it's done.** Flat glass is new: a plane whose material has "glass" (its refractive index) is a thin pane. A ray
that hits it goes straight on, tinted by the pane's colour (a thin pane barely bends it, so there's no refraction to
work out), plus a mirror ray weighted by Schlick's Fresnel, as for glass balls. Looking through doesn't use up a
bounce. The walkway's underside is gone.

**Cost:** on the walkway 12 to 21 ms, from 9 to 11 (every walkway pixel now traces two rays: through and reflected).

### 18. Glowing trim, signs moved, a glass cube (21 Dec 2026)

**Trim.** A thin cyan strip glows along the foot of every wall indoors, so you can see where you're walking in the
dark rooms. It costs nothing to speak of: nothing is added to the world, the walls just glow in their bottom 3 units
(world.json "trim"). Which walls: upright, from the floor up, indoors, and not a door, mirror or glass.

**Signs.** The zRay neon sign moved to the middle of the first room's north wall. Where it was, a new neon sign
points the way: a green arrow and EXIT to the left, GALLERY and a blue arrow to the right. Neon signs can now say
any words, in capitals with arrows, from a small set of straight-stroke letters (neon.h), with a second colour
after a |, and world.json can list several ("neon": [ ... ], each on its own wall).

**Glass cube.** The spinning cube is clear glass, with a very faint green tint. A ray bends going in, crosses the
cube (reflecting back inside off a face it meets too slantwise to leave, up to four times), and bends again
coming out, with a reflection on top weighted by Fresnel. It casts no shadow.

**Cost:** the first room 24 to 27 ms (from 23 to 24), the cube filling the screen close up 58 ms. The halls are
unchanged.

**Fix: the sphere room vanished from the far end of the walkway.** Not a distance cut-off: from there, the test
for "can you see the tunnel mouth from here?" (which only knows about walls, and the planetarium has none) said
yes, through the hill. So the program thought you were near the outside: it switched the sun on and drew the
outdoor things, and the geodesic dome, seen from inside, hid the hall and the sphere room. Now a room that sees
nowhere outside the rooms is always shut in, every room counts as inside the hill, and the geodesic dome is a shell
that only shows from outside. Rooms are still only skipped when they can't be seen from the room you're in (the
"sees" lists in world.json), never for distance. Far end of the walkway: 12.9 ms, from 14.3.

**Signs, again.** EXIT is red and GALLERY pink (orange was lost against the sandy stone), the sign is narrower so
both arrows are in the light, and the words' glass is thicker: as thick, for their size, as the zRay sign's.

**Cornell box moved 190 west**, so the passage from the hall comes into the middle of its north wall, which is now
two pieces, one each side of the doorway. The hall from it to the sphere room is 190 shorter; everything past that
stays where it was. Cornell box 13 to 14 ms, the hall 12 ms, as before.

**Lamps.** Lamp 4 (key 4) is now on at the start, at 80% of its old brightness, and lamp 5 off. First room 23 to 25 ms.

**Fix: the planetarium's music stuttered** while the renderer was busy. One thread read the file and decoded both
picture and sound, in the order they're stored; it waited whenever 6 pictures were ready and not yet shown, and the
sound behind them waited too. Now the sound is decoded as the file is read, and the pictures on a thread of their
own, from a queue of up to 10 seconds of packets. Test, 15 seconds on the walkway with the sound going to a dummy
device: the sound ran out 20 times before, none after; 60 pictures a second either way.

**The planet hall is dark glass**, walls, floor and ceiling, the same as the walkway. There's nothing behind them to
see, so it's a new material, "dark glass" ("backed": 1): only its reflection is traced, and only one, so the hall
isn't a hall of mirrors of mirrors. The hall 25 to 26 ms (from 16), looking back at the sphere room from it 36 ms.
**No trim in the sphere room** (`"trim": false` on a room). **The video's sound** now starts, from nothing, as you
enter the hall from the Cornell box, and grows to 80% ("volume") at the sphere room's west door.

### 19. Things you can push (21 Dec 2026)

Walk into a ball in the sphere room and it rolls away, bounces off the walls and knocks the others about. Walk into
one of the Cornell box's blocks and it slides along the floor in front of you, and stops when you stop. See
physics.h: it's all seen from above (a ball is a circle, a block a rectangle that keeps its angle, a wall a line),
in four small steps a frame. Two balls that meet share their speed as billiard balls do, losing a little; a ball
loses about half its speed into a wall. world.json: "physics": { "balls in": [ rooms ], "blocks": [ names ] }.

The renderer keeps the shadows of things that don't move (OPT 10), so a thing that's moving has its shadow traced
each frame instead. Once it's been still for half a second it goes to sleep: the lamps in its room throw away their
kept shadows and work them out again with it where it now is. So it's only slower while things are moving:

| view | still | balls rolling | a moment as things go to sleep |
|---|---|---|---|
| sphere room | 26 ms | 30 to 33 ms | 48 to 50 ms |
| Cornell box | 14 ms | 15 to 17 ms | |

Not done: balls don't turn as they roll (they're mostly mirrors, so it hardly shows), blocks don't turn when pushed
off-centre. (The light bounced off a block used to stay where it was worked out at the start: see 21.)

**Pushing, gentler; and pulling.** A pushed ball now rolls off at your walking speed along the push, no faster, and
keeps rolling when you stop. A block moves only while you push it. Hold the left mouse button with a ball or block
in the middle of the view (within 260) and you hold it at that distance as you walk and look about; let go and a
ball rolls on at the speed it was pulled. **Fixes:** a thing pushed into another room now belongs to that room (it
vanished when you followed it, as the room it started in wasn't in view), and when it stops, the lamps near where it
stopped (not those of the room it started in) work out their kept shadows again, so it casts a shadow there.

**The hall from the Cornell box to the sphere room has the mist again**, so it no longer snaps on as you step back into
the Cornell box: it comes on (and goes) at the sphere room's doorway instead. The hall 16 ms (from 13), looking from it
into the sphere room 28 ms (from 19).

**Each room's own air.** (First tried: easing the mist over a second after a doorway, then ramping it along the hall
by where you stand. Either way the mist went by the room your eye was in, so from the misty hall the sphere room's
black walls looked grey with mist.) Now a room with "fog": 0 is cut out of every ray: a ray from the hall stops
catching mist at the sphere room's doorway, and one from inside starts catching it where it leaves. Wherever you
stand, each room looks as it should, and nothing changes at a doorway. When nothing in view has any mist (the planet
hall, the planetarium) none is worked out. (A ray through a clear room and out into mist again keeps only the near
part.)

| view | eye's room | each room's own |
|---|---|---|
| hall, Cornell end | 17.9 ms | 18.3 ms |
| hall, corner, looking into the sphere room | 28.6 | 26.0 |
| hall, sphere room door | 23.4 | 29.3 |
| in the sphere room | 24.0 | 26.9 |
| in the sphere room, looking out into the hall | 13.8 | 17.6 |
| first room, Cornell box | 27.6, 14.4 | 27.2, 14.3 |

**Fix: mist on the planetarium's dome from the sphere room.** A ray that met the dome was counted as one that met
the sky, so the mist took it as going outdoors past the clear rooms, and the dome looked grey with mist from the
sphere room, then cleared as you stepped into the hall. It now counts as indoors. Also: the settings panel (Tab)
starts hidden.

### 20. A new way round (21 Dec 2026)

The neon sign hall now runs straight on west to a dead end, and the sphere room's door opens off its north side at
the end. The Cornell box sits along the south side of that hall with its whole north wall gone, so you look straight
in from the hall, as in the classic picture; its green wall is whole now. The sphere room, the planet hall and the
planetarium (with their lamps and the dome) moved 500 north to meet the hall, and the passage that went round the
back of the Cornell box is gone. The new hall is a room of its own, "west hall", with the hallway's mist; the video
comes up from nothing to full as you walk along it to the sphere room.

| view | time |
|---|---|
| down the hall from the neon sign | 20 ms |
| into the Cornell box from the hall | 18 ms |
| along the hall, back east | 26.5 ms |
| at the sphere room's door | 31 ms |
| in the sphere room | 29 ms, looking out of its door 15 ms (as before, from the same spots) |

**The Cornell box, more like the classic one.** A cube now, 400 each way (500 tall poked out of the top of the hill),
with its blocks where the original measurements put them (scaled from its 555): the short one front right, turned
one way, the tall one back left, turned the other, so from the hall you see two faces of each. The light is warmer
(1, 0.68, 0.36), and no trim. The bit of hall in front of it is as tall as the box, so from the hall you see all of it.
Looking in from the hall: 19 to 22 ms (18 before).

**And its light reaches the floor.** A glowing panel's light fades to nothing at its "reach" (460), and in the taller
box the floor is 400 below it, so it got almost none: no clear shadows round the blocks. Reach 800 now: the floor's
lit and the blocks' shadows show. 18 to 20 ms.

**And deeper.** The classic picture's camera stands well back from the box's open front. The hall won't let you stand
back that far, so the box is 380 deeper instead and everything in it (back wall, light, blocks) is that much further
from you: from the hall it looks much as from that camera. 780 deep now. From the hall 18.5 to 21 ms.

**The video's sound by how near you are.** (It rose along the old hall to the sphere room, by room, and stopped dead
if you stepped into the Cornell box.) Now it goes by how far you are from the planet hall's door, whatever room you're
in: "heard": { "at": [ x, z ], "near": 150, "far": 1700 }. Full within 150, nothing (and the video paused) from 1700:
it starts as you come along the hall past the neon sign, and is about a quarter up at the sphere room's door. The
Cornell box's light 10% dimmer.

**Fix: the sphere room's light popping on.** From the neon sign hall you can see down the new hall to the sphere
room's door and the light coming out of it, but the sphere room wasn't on the list of what's seen from there, so its
lamps were left out until you stepped into the new hall. A room can now say "seen from elsewhere": true, which puts
it in view from outside every room without making everything outside in view from it (which cost the sphere room 3
to 5 ms). Neon sign hall looking west 21 ms (from 16.6).

And only in the rooms on the way: "heard": { "rooms": [ "west hall", "cornell", "spheres" ], ... }, with the planet hall
and planetarium full as before. Never in the first room or the neon sign hall.

**SDL 3.4.22** (from 3.1.9, a preview built from source in January 2025): the official build for Visual Studio, in
C:\Libs\SDL3-3.4.22. Nothing in zRay had to change. Same speed (start 26.2 ms, Cornell 20.4, spheres 29.4, planet
hall 30.6, outside 23.3, both ways), the video's sound never ran dry in 15 s, and the walks all get through.

**Starship corridor** (beyond the walkway's far end): a sliding door out of the planetarium into a ship's corridor,
running 1800 long to your left and right. Consoles of dark glass on one wall (made:console, lit parts blink), a window
in every section of the other, looking out at space at warp (worked out per ray from its direction: streaks rushing
past, a glow ahead, a flash now and then). Ceiling light panels, glowing lines along the walls, a blue light from each
window that flickers with the view, sealed doors at the ends, deck signs (made:signs, our own dot font). The door slides
open as you come within 230 and shuts behind you with a whoosh; inside, the music stops and the ship hums (both sounds
made as they play, sound.cpp: nothing recorded). While the door is shut the two rooms don't see each other, so neither
costs anything from the other side.
- Corridor views 17 to 23 ms (looking along it 22, at a window 18, at a console 20). Glass in the windows was tried and
  dropped: its reflections took the window view from 17 to 41 ms.
- Other rooms within about 1 ms of before (start 26.5 / 27.6, Cornell 21.1 / 21.5, spheres 30.3 / 31.2, outside
  23.7 / 24.6, before / after; the PC was noisy by about 1.5 ms). Start-up's bounced light takes 0.9 s longer (37 lamps, from 19).

**Starship corridor, second go**, after the 1980s and 90s television ships' hallways: walls that round over into the
ceiling (three facets a side), a lit trough down the middle of the ceiling, a maroon rail at waist height with light
under it, cream walls with darker rounded pillars, carpet edge to edge, windows with their corners cut. Through the
open door you now also see the rooms the planetarium looks into (the walkway, the planet hall, the spheres).
Door sounds: a whoosh now plays every time (finished ones were never cleared, so after six there was no room).
- Away from the door 19 to 25 ms (was 15 to 20): the pillars cost about 3 ms, the cut corners about 1.
- Near the open door, looking through it, 30 to 36 ms: the rooms beyond are drawn now, as they should be.

**Starship corridor, third go**, from Dave's reference picture: stacked blue-grey padded panels with dark gaps between
(bevelled top and bottom), consoles set into the gap where the top panels would be, cross beams under a softly lit
ceiling, muted taupe frames and pillars, blue-grey carpet, orange doors, a dimmer ceiling light (emit 0.22, was 0.45;
the eye's exposure makes up some of it). The rail is gone. Away from the door 19 to 28 ms; looking back through the
open door up to 39 ms (the panels add about 2 ms).

**The whale bay** (through the corridor's south door, which now opens like the first one): cargo bay 2, 1400 by
1150, with a tank of water 1000 long and a humpback in it, built from 42 balls of varying size along a gently arched
spine, with knobs on its head, a small dorsal fin, long pale flippers and wide flukes (flat panels, dark above, pale
below). Its skin is made:whale, dark above and pale below. Signs are made:signs2. The ship's hum carries on in the
bay ("aboard" in world.json's starship).

The tank is a "simple" one (new): only its front is clear, and it isn't drawn at all. What's in the tank is seen
straight, as everything else is, and each pixel is then tinted by the water its ray crossed on the way (water_view).
Nothing bends, but it costs a fraction: the bay was 60 to 110 ms with real glass and water, and is 20 to 33 ms this way.
Tanks can also say what lights their water ("light", for indoors: the water's glow was the day's, far too bright
here), and which walls are clear ("clear"; the others are solid, "inner" and "outer" colours). And the underside of a
tank's water no longer follows its mirror image: from below, that was bounce after bounce for every pixel (one view
went from 221 ms to 53 ms with that alone).
- The corridor is about 3 ms slower than before the bay (34 to 37 ms in its slowest view), and I haven't found why:
  removing any one part of the bay doesn't bring it back, only removing all of it.

**Whale song** (sound.cpp, sound_whale): made as it plays, like the hum. Phrases of two to four calls, a rest of
four to nine seconds between phrases: slow moans that rise and fall, whoops up, thin high cries, low rattling
groans. Each is a gliding voice with a few harmonics and a slow vibrato, dulled as under water, with two long
crossed echoes for the steel tank. Heard in the whale bay ("song" in world.json's starship), faintly through the
open door.

**The whale's flippers flap** ("flappers" in world.json; flap() in engine.cpp, once a frame before it's drawn): both
turn together about their roots, 7 degrees up and down every 5 seconds. The whale itself stays put (swimming was
tried and dropped: Dave wanted it still). The flippers shade nothing ("shades" false): moving shadows are traced live,
and with the whole body moving that had doubled the bay's cost. Bay views are as before, 20 to 33 ms.
ZRAY_FLAP_T (seconds) sets the moment, for pictures.

**Star field in the whale bay's north wall, fixed.** From inside the bay, the north wall west of the door (and the
door's trim on the bay side) showed the corridor's warp star field, or black. The wall sits at z -1252, just outside
the bay's room box (it ended at -1253), so it belonged to no room, and the bay can't see "elsewhere": it wasn't drawn,
and rays went on through to the corridor's star-field boxes. The bay's box now runs to -1251. That overlaps the
starship's box by two units, and a thing used to belong to a room only when both its corners' first room was the same,
which the overlap breaks; so now a thing belongs to the first room whose box holds it whole. That also gives 25 other
things a room (the planet hall's walls, the planetarium walkway's rails); views there look the same. Timings about the
same or a little better: bay views 30.4 to 32.1 ms before, 28.0 to 30.4 after; corridor 36.2 / 27.8 ms before,
35.9 / 27.1 after.

### 21. Bounced light follows a pushed block (22 Dec 2026)

**Before:** the light bouncing round the rooms was worked out once, at the start. Push a white block from the green wall
to the red one and its side stayed green, and the floor and walls kept the colour and shade it gave them where it was.

**After:** once a block has stopped (the half second until it goes to sleep), the light is worked out again with it
where it now is, and fades over in 0.7 s. Nothing is worked out while it moves. A ball doesn't start it: balls aren't
part of the bounced light.

**Only in the rooms you name:** world.json, `"bounce": { ..., "rooms": [ "cornell", "west hall" ] }`. Only the room the
block stopped in and the one it came from are done, and only if they're on the list. The rest of the map keeps the
light it had, and that light still shines into the rooms being done. Without a list it's all as before. A block
dragged into a room that isn't listed keeps the light it last had.

How: a few threads work on a copy of the walls while the frames go on. Push the block again before it's finished and
it's dropped, and done once the block stops. See bounce_refresh_work() in engine.cpp.

Measured on the laptop, 1280x720, 16 threads, looking into the Cornell box from the hall:

| | |
|---|---|
| Cells worked out, Cornell box alone | 4097 of the map's 51422 |
| Time in the background | 0.8 s (1.0 s for the Cornell box and the hall, 4833 cells) |
| Frame while still, before it / during it and the fade / after | 42.6 / 44.8 / 41.1 ms (the laptop was noisy by several ms) |
| Longest frame, still / during it and the fade | 54 / 65 ms |
| Start-up's bounced light, whole map | about 3 s (from about 4): walls no ray from a spot can hit are left out first |

**Checked** against a world with the block put there from the start: the light in the box is 0.0014 off on average (it
was 0.012 off before), and the finished pictures differ by more than 8/255 in 7 colour values. At the start the
picture is as before, to within 1/255. Pushing it again part way through gives the same light in the end; reloading the
world or closing part way through is safe.

**Tried:** low-priority threads. Just as quick on an idle laptop, but 37 s with other programs using the processor.

**Balls block and throw bounced light.** Roll a ball into the Cornell box and it now stands in the bounced light as
a small box of six sides, 1.6 times its radius across, 2 x 2 cells a side: it's in the way of light coming off the
walls (and of the lamps, for that), it throws its own colour (a shiny ball counts as a dull one of its colour), and
the ball itself is lit by what lands on its box's sides. A ball coming to rest redoes the light like a block does.
Under the gold ball the floor gets darker and the block beside it picks up gold (up to 42/255 off without it).
Frames the same (Cornell box with the ball in it 22.3 / 22.7 ms, with and without); the redo 341 ms (from 351);
start-up's bounced light 2.6 s (from 2.4: 18 balls, 432 more cells).

**The whale has a name:** the cargo bay sign's small line reads "GRACIE - QUIET PLEASE" (was "HUMPBACK WHALES  QUIET
PLEASE"), made:signs2 in starship.h.

**Balls, only in the rooms redone.** A ball's box counts only while the ball is in a room "bounce" lists (the Cornell
box, the west hall), so the sphere room's light is as it was, and there's no dark patch left where a ball was taken
from. A refresh waits only for things moving in those rooms: a ball still rolling in the sphere room doesn't hold up
the Cornell box. Start-up's bounced light 2.4 s again.

**Balls come to rest sooner** (physics.h): a little more drag (0.8 a second, from 0.6) and a rolling resistance that
takes 12 a second off a ball's speed, so it stops instead of creeping. A ball sent off at 200 now rests after 3.8 s,
200 away (was 10.5 s and 333); at 100, 3.0 s (was 9.3); at 400, 4.6 s (was 11.6).

### 22. F1 goes to every place (22 Dec 2026)

**Before:** F1 jumped between the starting room and outdoors. **After:** each press goes to the next of seven places: the
starting room, outdoors, the Cornell room, the sphere room, the planetarium, the starship corridor, cargo bay 2, and
round again. "Next" is after the place you're in, however you got there. The top bar names it. The list is `"places"` in
world.json (it replaces `"outside"`): add one, or change where you stand, there.

The brightness is now right from the second frame after a jump. It used to be set from the place you'd just left, then
ease over: outdoors came up three times too bright. Something you're holding when you jump stays behind. No change in
frame times.

### 23. Things to use: the ADD KRILL button (22 Dec 2026)

A big red button on a stand at the far left of the whale tank, by the whale's mouth, with a sign over it. Press it and
1500 krill burst into the water in front of the whale's mouth and drift down.

**Things to use.** Look at one from near enough and a small dot fades in at the middle of the view; look away and it
fades out. Left click uses it. Balls and blocks don't show the dot; holding the button still drags them. Within 2
degrees counts as looking at it, and nothing may be in the way. They're listed in world.json, `"interactive"`: the
start of the parts' names, what it does, how near you must be, and how far it moves in when it's pressed. A new kind
needs a line in use() in engine.cpp.

**The krill** (krill.h) slow down in the water, sink each at its own speed, swirl, and flick backwards now and then.
They slide off the whale, lie on the bottom for 14 to 26 seconds, then fade. Each press adds more, up to 4500; past
that the oldest fade early. The numbers are in world.json, `"krill"`.

No ray looks for a krill, and they cast no shadows. Once a frame each is projected onto the screen, lit, and tinted by
the water in front of it, and each tile then draws the ones that touch it over its finished pixels, wherever nothing
nearer was hit.

Milliseconds a frame, desktop, 24 threads, looking at the whale's mouth past the button:

| | |
|---|---|
| No krill | 23.1 |
| 1500 krill, 4 s after a press | 22.4 |
| 3900 krill, the button pressed six times | 23.2, and up to 0.7 more to move them |

The rest of the world is unchanged: seven views are within 1 ms of the code before.

### 24. A more accurate whale: flippers, dorsal fin and head bumps (22 Dec 2026)

**Before:** each flipper was two flat pieces. The dorsal fin and three head bumps were in world.json but never drawn,
because their radius had no decimal point. **After:** the flippers are one smooth solid shape, a third as long as she
is, thick along the front with ten knobs, thin at the back, pale with dark blotches (made in code, no image). They still
flap gently, and now bend as they go. There's a small hooked dorsal fin on a low hump, and 18 bumps on the head and chin.

**The shape** (fin.h, object type 5 in world.json) is a formula: a squashed egg at every point along, looked up in a
table. A ray that touches the box round it walks up to the surface. A ball round the fin stands in for it everywhere
else in the engine, and marks which fin it is (`ZRay_Object::fin`). Of 10,000 rays checked against tiny steps, 36
differed, 30 of them missing a sliver at an edge.

**The light** on a fin is worked out on a grid over it, each point once a frame when a pixel first needs it, and pixels
blend between points. Lighting every pixel instead cost about 5 ms more in the "under" view. Fins cast no shadow, as before.

Milliseconds a frame, best of five runs each, desktop. The PC was busy on and off, so single runs varied a lot:

| | Before | After |
|---|---|---|
| Coming into the bay | 32.9 | 33.2 |
| Beside the button | 19.7 | 20.5 |
| Looking up from the glass | 28.9 | 30.5 |
| From the far end | 28.5 | 30.5 |
| A flipper filling the view ("under") | 30.3 | 35.3 |
| The starting room | 32.5 | 32.7 |

### 25. Physics no longer slows down as the world grows (22 Dec 2026)

**Before:** every frame, four times over, each ball and block was tested in full against every wall in the world, near
or far, and each test allocated memory. That was 3.9 ms a frame with the shuttle dock in, and it grew with every wall
added anywhere: the cause of the corridor's 3 ms slowdown when the cargo bay went in. **After:** a wall that's
nowhere near is passed over with four comparisons: 0.14 ms. (World::off_walls in physics.h.)

**Checked:** pushing balls and blocks about in the rooms leaves all 28 bodies in exactly the same places
(handover\bench\push_t).

### 26. A turbolift, a shuttle dock, and a shuttle (22 Dec 2026)

**The turbolift** is behind the corridor's north door, which used to be sealed. On its back wall is a glass panel of
buttons: SHUTTLE DOCK and CORRIDOR work; BRIDGE and ENGINEERING are dim, for later. Press one and the door shuts, bars of
light run past in the walls for 3 seconds, and the door opens somewhere else. There are two cabins that look the same.
While the door's shut you're moved to the same spot in the other one, turned to match. Only the "you are here" line
changes. Step out before the door shuts and it doesn't go.

To add a stop: another cabin() in dock.py, with a room, a door, a line in world.json's `"lifts"`, and its buttons
(`"interactive"`, `"does": "lift"`, `"to"` the cabin's name). See Lifts in engine.cpp. Buttons can now be `"exact"`: you
have to look right at one, as they're close together.

**The dock** is at the stern, open to space behind a force field, with the stars streaming away. Pale walls, ribs with
strips of light, desks with screens, and a polished floor (`"reflect": 0.2`) with a landing ring. A low kerb stops you
walking out. **The shuttle**, Kea, stands on the ring with its ramp down: walk in, between the seats, to the front window.
It's all flat pieces; a sloping shape is two overlapping parallelograms, one a hair behind the other, or they shade each
other in specks. F1 goes to the dock after the cargo bay. All the pictures are drawn in starship.h.

**Through an open door** you now see on only into rooms whose own doors are open. It used to light and draw the planetarium
and the cargo bay from the lift, though their doors were shut.

The dock, the lift and the shuttle are made by handover\generators\dock.py: run it last, after whale.py and ship3.py.

Milliseconds a frame, desktop, 24 threads. "After" has entry 25's fix in it too:

| | Before | After |
|---|---|---|
| The starting room | 38.0 | 36.7 |
| The corridor | 34.8 | 33.3 |
| The corridor's north door | 20.2 | 20.8 |
| Cargo bay 2 | 31.0 | 29.0 |
| In the lift, door open to the corridor | | 20.3 |
| Out of the lift into the dock | | 18.7 |
| The dock | | 21.5 to 24.4 |
| In the shuttle | | 27.1 |

### 27. The whale's tail, and water that moves (22 Dec 2026)

**The tail.** The flukes were flat pieces; now they're two fins like the flippers (entry 24): thick, swept back, dark
above and pale beneath. The last third of the body bends gently up and down, 16 units at the end, once every 7 seconds,
with the fluke tips trailing. The rest of her stays put. It's the `"tail"` line of world.json's `"flappers"`. The part
that moves no longer casts a shadow, because the walls' shadows are kept from start-up and would stay where they were.

**The water.** The surface over the whale was dead still: waves were only worked out when the outdoor pool could be seen.
Now they're worked out in the cargo bay too, so the lamps above ripple. Where the surface acts as a mirror, it shows the
tank's depths by how far off they are the way each ripple faces, without following a ray. Those ripples are drawn 2.5
times steeper than they are, or the water looks still from the bay's floor.

Milliseconds a frame, best of four runs each, desktop:

| | Before | After |
|---|---|---|
| Coming into the bay | 29.7 | 27.5 |
| Looking up from the glass | 28.3 | 27.4 |
| A flipper filling the view | 32.5 | 32.6 |
| The tail | 29.4 | 26.9 |
| Up at the water | 34.4 | 35.7 |
| The starting room | 30.7 | 30.7 |
| Outdoors | 10.4 | 10.3 |

### 28. The turbolift: a door frame that stays, longer rides, a simpler panel (22 Dec 2026)

**The door frame** vanished in the corridor's cabin while its door was shut, leaving black either side of the door. The
wall round it lay where the lift's room box overlapped the corridor's, so it belonged to the corridor, which isn't drawn
through a shut door. The rooms now meet in the middle of the door's thickness, and the doorway's lining is in two halves,
one for each. Most pixels with nothing drawn in them, in any frame of a ride facing the door: 149,040 before, 356 after
(the black of space, seen before the door shuts).

**A ride** moves for 6.4 seconds (was 3.2). RIDE_TIME in engine.cpp.

**The panel** has just its four buttons, all grey but one: where you are or, once you've pressed one, where you're going.
light_buttons() in engine.cpp picks between the two halves of made:lift. No change in frame times.

handover\bench\ride_t rides in real frames, looking at the door and the panel, and counts black pixels.

### 29. Meshes, and a shuttle without holes (22 Dec 2026)

**A mesh** is a new kind of object in world.json, next to the planes, balls and boxes, which all still work. It's a list
of points, and faces of 3 or 4 corners that say which points they use. Faces that share points can't have a gap between
them. A mesh has parts, each with its own finish:

    { "type": 6, "desc": "a wedge", "points": [ [0,0,0], [50,0,0], [50,0,80], [0,0,80], [0,-40,0], [0,-40,80] ],
      "parts": [ { "material": "matte", "colour": [0.6,0.6,0.6,0], "faces": [ [0,1,2,3], [4,5,2,1], [0,4,1], [3,2,5], [0,3,5,4] ] } ] }

Going round a face's corners a, b, c in order, (b - a) x (c - a) points out of the solid; a face is only seen from that
side. A part can have "texture" and "uvm" too.

A face is a plane like any other, whose far edge may now be cut at a slant: `cut` in ZRay_Object. 0 is a parallelogram,
1 a triangle, and in between is a four-sided face with two sides parallel. Any other four corners become two triangles.
So faces get everything planes have: soft shadows, kept shadows, dark corners, bounced light, mirrors, and you can't walk
through them. They're searched one after another, 8 at a time, so this is for things with up to a few hundred faces.

Slanted panels were being shaded as if their corners were square: shadows, corners and bounced light measured along the
sides instead of across them. That's right now for old slanted planes as well as meshes.

**The shuttle's hull** is one closed mesh of 47 faces: skin, lining, and the edges of the hatch and windows between. Gone:
the gaps in the lining, the hole between the desk and the window, the panel sticking out of her side (the inside of her
nose was wider than the hull there), the struts and benches that came through the walls. The speckled patch in the window
was the desk's screen: its small print, seen nearly edge on from outside. The desk now reaches the walls and the window,
and has a lip that hides the screen from out there.

- Is it closed? handover\bench\mesh_t: 246,125 rays, most aimed right at the edges between faces, from inside and out: none got through.
- Are the shadows right? handover\bench\ref_t: the quick soft shadows against 300 rays a lamp, 4,377 spots on the shuttle: 0.0035 of a lamp off on average, 22 off by more than a tenth.

Milliseconds a frame, best of two runs each, desktop:

| | Before | After |
|---|---|---|
| In the cabin, looking forward | 19.7 | 18.1 |
| At the desk | 28.7 | 24.5 |
| Outside, the right side | 28.6 | 25.2 |
| Outside, the nose | 31.6 | 25.8 |
| Behind her | 20.7 | 20.6 |
| The starting room | 30.2 | 30.4 |
| The corridor | 33.2 | 33.9 |
| Outdoors | 26.3 | 26.4 |

### 30. Smooth meshes, and rounded engines for the shuttle (22 Dec 2026)

The meshes above are flat-sided. Add `"smooth": 40` to a part and it's drawn as a curved surface: where two faces meet at
less than 40 degrees, the edge between them disappears. `"biggest": 24.0` is the longest a triangle's side may be; longer
ones are halved, as some of the light is worked out at the corners.

Each smooth part is one object, whatever it's made of. Its triangles go in a tree of boxes, the one the hill uses, so a ray
only tries a few of them. It throws and catches soft shadows, darkens corners, is lit by bounced light, shows in the
floor, and you can't walk through it. It can't be glass or have a picture on it yet, and doesn't get in the way of bounced
light. See mesh.h.

The shuttle's engines were boxes with half a ball on the front. Now they're rounded, with a domed red cap and a glowing
vent: 8,688 triangles in all.

Three things made that affordable:

- How much of each lamp gets to each corner is worked out once and kept, then blended across the triangle.
- The shadow a mesh throws on a wall or floor takes 24 rays a spot, so it's kept with the wall's other shadows.
- Once a frame, each mesh notes which lamps can't reach it, and which have nothing moving in between.

Milliseconds a frame, best of two runs each, desktop. "Boxes" is entry 29, "at first" is before those three:

| | Boxes | At first | Now |
|---|---|---|---|
| Outside, the right side | 25.1 | 31.1 | 27.0 |
| Outside, the nose | 25.7 | 30.0 | 27.2 |
| Close to an engine's front | 19.8 | 40.7 | 23.4 |
| Close to an engine's side | 15.2 | 34.8 | 22.3 |
| Behind her | 19.2 | 30.7 | 22.2 |
| In the cabin | 18.1 | 21.3 | 18.8 |

The starting room is 30.5 before both entries and 30.8 after. Starting up takes about 0.6 seconds longer.

### 31. Two fixes: F1 in the sphere room, and balls taken outdoors (22 Dec 2026)

**F1** put you 14 units behind the sphere room's wall. Now it's inside. handover\bench\places_t lands on every stop and
walks eight ways from each: you can get about from all of them.

**A ball taken outdoors** lost its shadow once it stopped. To save time, the lawn only looks for shadows near the things
standing on it, and that area was worked out once, at the start. While a ball moves its shadow is traced separately, so it
had one until it came to rest. The area is now worked out again whenever something stops or starts: outdoor_things() in
engine.cpp. The sun's kept shadows on walls near the tunnel mouth are redone then too.

A ball outdoors was also still lit as if it were in the hill, so the sun hardly touched it. Now it counts as outdoors.

handover\bench\sunball_t puts three balls on the lawn and compares the picture before and after they stop: 6,927 pixels
differed, now 67.

### 32. Models from files (22 Dec 2026)

A .glb, .gltf or .obj file in `models` and a line in world.json's `"models"` list puts a model in the world. The README says
how. The files are read by model.cpp, which needs no library. PNG pictures go through SDL and JPEGs through Windows.

Each kind of surface in a model becomes one smooth mesh (entry 30). New for those:

- **Pictures and colours** per triangle, with smaller copies for the distance, and holes where a picture is cut out.
- **Thin sheets**, such as leaves, can be seen from both sides, and each side has its own light.
- **Bounced light** comes from a coarse grid of spots around the model instead of every corner, so big models aren't slow.
- **Walking into one** uses its tree of boxes too.

The first model is a potted plant in the shuttle dock: 16,576 triangles, made by tools\make_plant.py.

Milliseconds a frame, best of two runs each or more, desktop:

| | Before | Now, no models | Now, with the plant |
|---|---|---|---|
| Starting room | 31.9 | 32.5 | |
| Corridor | 32.8 | 33.7 | |
| Close to an engine | 20.2 | 20.3 | |
| Outdoors | 25.6 | 22.8 | |
| Shuttle dock | 26.0 | 25.2 | 27.6 |
| Looking at the plant | | 24.5 | 28.5 |
| The plant filling the view | | 24.4 | 37.9 |

A 194,400-triangle ring took half a second to load, and ran at about 30 ms a frame. A file that's damaged, too big, or
squeezed with Draco is refused with a reason on screen. handover\bench\models_t tries 2,940 damaged files: none crashed it,
and none took over 0.12 seconds.

### 33. Quicker curved meshes and models (22 Dec 2026)

When a ray hit a smooth mesh, the tree of boxes gave the distance and which group of 8 triangles it was in. All 8 were then
tested again, one at a time, to find which one. Now it's noted when it's found. The distances and triangles are the same on
every ray that was recorded and compared, and in the pictures only the stars, the water and the consoles differ, which move.

Milliseconds a frame, two runs each, turn about, desktop:

| | Before | Now |
|---|---|---|
| Beside a shuttle engine | 25.4, 25.5 | 21.1, 21.0 |
| An engine's front | 24.8, 24.8 | 24.0, 23.7 |
| Shuttle dock | 26.9, 26.9 | 26.3, 26.2 |
| The plant, close | 32.6, 32.6 | 28.9, 28.3 |
| Outdoors | 23.2, 23.2 | 23.2, 23.1 |

This came out of comparing zRay's tree with tinybvh (github.com/jbikker/tinybvh). Dave decided to keep zRay's own: tinybvh
was about 1 ms a frame slower outdoors, and no quicker than this on meshes. It builds its tree far faster, which would only
matter for models of around a million triangles.

### 34. Cargo bay 2 on a deck of its own (22 Dec 2026)

The bay was through the corridor's south door. It's wider than the corridor, so its side should have shown from the windows,
and there were only stars. Now it's on deck 12, and the turbolift goes there: the door opens on the whale, centred.

- **The corridor** is straight, and its south end has a plain door that doesn't open, for later.
- **The lift** has a third cabin, facing the tank, and a CARGO BAY 2 button on every panel. The panel is a little taller. Its
  picture, made:lift, now has room for eight buttons.
- **In the world** the bay moved 400 south, to leave room for the cabin between it and the corridor's end. The krill, the
  flippers' middle and the F1 stop moved with it. If the bay moves again, those three lines in world.json are moved by hand.
- **The deck sign** over the bay's door faced into the wall, so it was never seen. It's turned round, over a TURBOLIFT sign.

Milliseconds a frame, two runs each, turn about, desktop:

| | Before | Now |
|---|---|---|
| Starting room | 30.8, 31.0 | 30.8, 31.0 |
| Corridor, from the north end | 32.3, 32.1 | 32.0, 32.2 |
| Corridor, by the planetarium's door | 34.6, 34.5 | 33.4, 33.5 |
| Corridor, looking out of the windows | 26.3, 26.3 | 25.7, 25.6 |
| Cargo bay 2 | 27.7, 27.6 | 27.9, 27.7 |
| In the bay, looking back at the lift | | 24.7, 24.7 |
| In the lift, door open on the whale | | 19.2 |

The starting room's picture is the same, pixel for pixel.

### 35. A roomier turbolift (22 Dec 2026)

It felt cramped. All three cabins are now 200 wide, 186 deep and 216 high (were 160, 160 and 204), so there's a third
more width to walk about in, and a fifth more depth. The door, the buttons and the bars of light are the same size. 186 is as deep as
the corridor's and the dock's cabins can go, as they lie end to end. The sizes are DEEP, HW and `top` in dock.py.

Milliseconds a frame, two runs each, turn about, desktop:

| | Before | Now |
|---|---|---|
| In the lift, facing the buttons | 22.7, 23.4 | 15.7, 15.5 |
| In the lift, door open on the corridor | 23.6, 24.2 | 21.0, 23.1 |
| In the lift, door open on the whale | 16.0, 16.0 | 15.6, 15.9 |
| In the lift, door open on the dock | 17.4, 17.8 | 17.2, 17.4 |
| The corridor | 34.2, 33.6 | 34.2, 34.6 |

### 37. Slowest tiles first (22 Dec 2026)

The screen is cut into 576 tiles, and each thread takes the next one when it's free. They went out from the top left to the
bottom right, so a slow one could start last, with every other thread waiting for it. Dave's idea: time every tile, and hand
them out slowest first on the next frame. What's left at the end is quick ones. See `order_tiles()`.

A typical tile takes about 1 ms indoors and 0.4 to 0.7 outdoors. The slowest one takes 2 to 15 ms, up to 46% of a frame, but
it starts early now, so it fits and there's no need to split it. With a lot of sky, one of the slowest tiles was the last
to finish in every frame, as the ground is at the bottom.

Milliseconds, desktop, old and new turn about in one run (quarter of frames were quicker than this). "Wait" is how long a
thread sits idle at the end of a frame, on average:

| | Frame before | Now | Wait before | Now |
|---|---|---|---|---|
| Starting room | 35.3 | 35.2 | 0.45 | 0.29 |
| Outdoors | 22.4 | 22.4 | 0.28 | 0.18 |
| Outdoors, mostly sky | 15.4 | 14.7 | 1.02 | 0.17 |
| The same, turning | 15.0 | 14.3 | 0.89 | 0.13 |
| Sphere room | 33.3 | 32.8 | 0.81 | 0.20 |
| Planetarium | 11.1 | 10.6 | 0.78 | 0.12 |
| Planetarium, turning | 11.4 | 10.8 | 0.85 | 0.12 |
| Corridor | 31.7 | 30.7 | 1.35 | 0.05 |
| Cargo bay 2 (half of frames quicker) | 27.6 | 26.8 | 1.31 | 0.22 |

The picture is the same, pixel for pixel, with the clock held still.

### 38. Exact cylinders and capsules (22 Dec 2026)

Pipes, rails and pillars as mathematical shapes, not meshes: round however close you get. A new kind of object in world.json:

    { "type": 7, "desc": "a pillar", "a": [0,-400,0], "b": [0,100,0], "r": 24, "material": "matte", "colour": [0.5,0.5,0.5,0] }
    { "type": 7, "desc": "a rail", "a": [0,30,0], "b": [0,30,200], "r": 4, "round": true, "material": "door metal", "colour": [0.7,0.5,0.2,0] }

"a" and "b" are the middles of its two ends, at any angle, and "r" is how thick it is from the middle out. Without "round"
the ends are flat; with it they're round, and reach r past a and b. It can have "texture" and "uvm" too. See tube.h.

They're lit, shaded, bumped and mirrored like anything else, shade other things softly, get dark corners and bounced light,
and stop you and anything you roll at them.

**What they don't do:** be glass; throw shadows in the mist; get in the way of bounced light; or be pushed. One thinner than
5 doesn't darken the corner where it meets a wall.

**In the shuttle dock:** four pillars with collars under two of the beams, three pipes along the west wall, and a yellow
handrail either side of the way to the shuttle. 27 shapes, made by dock.py. The F1 stop "the shuttle dock" shows them all.

**Shadows.** The first version doubled the dock's frame, to 54 ms. A spot half in shadow is tested against everything that
might be in the way, and thin things make a lot of half-shadow. Now the kept shadows also note which cylinders shade each
patch, and where nothing else does, so those spots test one or two cylinders and no walls. Rays off mirrors test 8 cylinders
at a time.

Milliseconds a frame, desktop, best of several runs each (a tenth of frames were quicker). The meshes are the same 27 shapes
with 48 sides, smoothed: 771,784 triangles.

| | Without | Cylinders | As smooth meshes |
|---|---|---|---|
| Dock, from the F1 stop | 26.5 | 30.4 | 33.6 |
| Dock, up against a pillar | 18.7 | 25.0 | 30.1 |
| Bounced light, at the start | 5,800 | 7,400 | 19,100 |

| Other rooms | Before | Now |
|---|---|---|
| Starting room | 35.7 | 35.5 |
| Cornell room | 16.2 | 16.2 |
| Sphere room | 33.0 | 33.1 |
| Outdoors | 22.9 | 23.0 |
| Cargo bay 2 | 27.2 | 27.1 |
| Corridor | 32.0 | 31.5 |

- Is the shape right? 39,994 rays at random cylinders and capsules against feeling the way along each ray in small steps:
  24,272 hits, none missed, none false, none in the wrong place.
- Are the shadows right? 4,944 spots against 1,000 rays a lamp: 0.013 of a lamp off on average, 38 off by more than 0.15.
- Can you get into one? 860 walks about the dock and 532 rolls of a ball: never.
- Other rooms' pictures, clock held still: the same pixel for pixel, but for 28 pixels of the starting room, one step of 255
  off, and the planetarium's film seen from the sphere room.

### 39. Smooth meshes seen from close up (22 Dec 2026)

A smooth mesh is held by a ball, and a ray heading away from the ball's middle was taken to miss it. True from outside the
ball, but a tall or long mesh has a big one, and close up you're in it: a pillar made as a mesh lost everything below eye
level. Reflections did the same: there was a pink patch on the dock's floor by the shuttle's engine. Both are fixed, but for a few
pixels along the edge of that patch.

No change in frame times: every room within 0.4 ms of before, some up and some down. With the whole pillar drawn, the meshes in
38 take 33.7 and 29.3 ms.

### 40. Bloom: a glow round bright things (22 Dec 2026)

**Before:** a lamp was a flat, hard-edged disc. A screen can't go past white, so nothing said it was brighter than paper.

**After:** whatever is brighter than white spills a soft glow over what's round it, as it does in a lens or an eye. Lamps,
the sun, the vending machine, the ceiling panels and the ship's windows show it most. The neon signs change only a little,
as they already light their wall. F8 switches it, and `"bloom": { "strength": 1.0 }` in world.json sets how strong it is.
Without that line there's none.

**How:** once every tile is drawn, the same threads make a half-size picture of just what's past white, halve it five more
times, blur each size, and add them all back together. See bloom.h. Lamps are drawn in their own colour, never past white,
so for the glow they count as three times as bright. The lamp itself looks as it did. The dimmest lamp in the first
room doesn't get past white even then, so it doesn't glow.

**The after-stage** is the new part that other effects can use (see "The after-stage" in engine.cpp). With bloom on, the
tiles no longer go straight to the screen. They leave their colours, before the roll-off to white, and how far away each
pixel is. Work on the whole picture follows in steps, each shared out among the threads. With bloom off there are no steps
and nothing is different.

Milliseconds a frame, desktop, on and off turn about, the best of several short runs, with the spinning cube held still:

| | Off | On | Costs |
|---|---|---|---|
| Starting room | 27.9 | 30.1 | 2.2 |
| Outdoors | 23.2 | 25.4 | 2.2 |
| Cornell room | 16.5 | 18.9 | 2.4 |
| Sphere room | 33.2 | 35.6 | 2.5 |
| Planetarium | 11.1 | 13.9 | 2.8 |
| Corridor | 31.6 | 33.6 | 2.0 |
| Cargo bay 2 | 27.3 | 29.7 | 2.5 |
| Shuttle dock | 30.6 | 32.8 | 2.2 |
| The zRay sign | 21.4 | 23.7 | 2.3 |

Switched off, it's within half a millisecond of the version before: 0.2 to 0.5 slower in three views here, and as much
quicker when it was tried without the cylinders.

**Checked** with handover\bench\bloom_t:

- Off, the picture is the same as before, pixel for pixel, in 14 views. Outdoors and in the dock that needs one thread: with
  24, a few pixels differ by 1 in 255 from run to run, and did before.
- On, 1, 7 and 24 threads give the same picture, and so do standing still and moving.
- Turning and walking past the signs and the shiny balls, the glow never jumps by itself. It does change as something bright
  goes off the edge of the screen, because only what's in the picture can glow.

> **Lesson:** hold everything still but the thing you're timing. Bloom seemed to cost 6.9 ms in the starting room. It was
> the spinning cube, which costs more at some angles and was always at the same ones when bloom was on.

### 41. Bloom at a third of the cost (22 Dec 2026)

**Before:** bloom took about 2.3 ms a frame. Timing each step showed that the first and the last, which only read the
full-size picture and write another, took 1.4 of it. The threads were waiting for memory, not doing sums.

**After:** about 0.7 ms, and it looks the same: no pixel in 13 views differs by more than 1 in 255.

- **Each tile finds its own bright parts** as soon as it's drawn, while its pixels are still in the processor's cache, and
  makes its piece of the next two sizes down.
- **The picture is kept in 8 bytes a pixel**, not 20: "half" numbers, which still have 8 steps for every one the screen can
  show. How far away each pixel is stays with the tile, for an effect that needs it to keep.
- **The biggest blur is only done near tiles with something bright in them.** Elsewhere the answer is nothing.
- **Two steps after the tiles, not six.** The last takes a band of the screen and does all that's left for it, from the
  blur to the screen, in a little memory of its own.

Milliseconds a frame that bloom adds, desktop, on and off turn about:

| | Before | Now |
|---|---|---|
| Starting room | 2.2 | 0.8 |
| Outdoors | 2.2 | 0.7 |
| Cornell room | 2.4 | 0.9 |
| Sphere room | 2.5 | 0.6 |
| Planetarium | 2.8 | 0.7 |
| Corridor | 2.0 | 0.6 |
| Cargo bay 2 | 2.5 | 0.6 |
| Shuttle dock | 2.2 | 0.8 |
| The zRay sign | 2.3 | 0.8 |

**With bloom off**, entry 40 had made zRay 0.3 ms slower. Six runs each, turn about, showed it was real. finish() had been
given the extra work of both cases; now it's as it was, and bloom has its own, keep(). The middle of six runs:

| | Before bloom | Entry 40, off | Now, off |
|---|---|---|---|
| Starting room | 27.5 | 27.8 | 27.5 |
| Shuttle dock | 30.3 | 30.6 | 30.3 |
| Outdoors | 22.9 | 23.2 | 23.1 |

Off, the picture is still what it was before bloom, pixel for pixel. On, it's the same with 1, 7 and 24 threads, moving or
still, and the glow is as steady as before.

> **Lesson:** find out whether it's thinking or waiting. Most of bloom's time was waiting for memory, so quicker sums
> wouldn't have helped. Touching each pixel fewer times, while it's at hand, did.

### 42. A marble David, and light that soaks in (22 Dec 2026)

The hall by the Cornell room is longer and has a second doorway, to a dark gallery with a marble bust of David (credit in
CREDITS.md). `scatter.h`, F9, and `"scatter"` on a material.

- **The light is worked out per corner of the mesh, per lamp, at the start.** First what lands on each corner, with shadows,
  then what comes out at each from all the others (the dipole law of Jensen and others, with their figures for marble). Far
  corners count in bunches. While drawing, it's only blended between three corners. The shine on top is still per pixel.
- **It's an average**, divided by what it would be with everything lit. Without that, uneven corners gave white blotches.
- **No light across gaps.** If the straight line between two corners leaves the stone, that pair doesn't count. Before, the
  worst spot was 9% of the brightest light too bright (one corner in 40 looked at); now 1.6%.
- **Things that move** aren't in what's kept. Their shadows are always worked out live, moving or still, so nothing changes
  when they stop: at most 3 steps of 255 on David, with the effect on or off. Those shadows don't soak in. If a lamp moves, all is worked out again (about 0.3 s).
- **`"scatter": 10`**, ten times further than real marble, so it shows. 16 looked like wax. The nose only softens; the ear and curls glow.
- Costs 0.3 s at the start and 2.6 MB (55,940 corners, 2 lamps).

**Lamps that stay in their room.** The gallery's two lamps cost the hall 2 ms, though little of their light got there. Now
both are spotlights that point away from the door, marked `"stays in room"`, and what's in other rooms skips them, the mist
too. The picture is the same to within 1 step. Spotlights now also fade out at their `"reach"`, as other lamps do.

Milliseconds a frame, desktop, 24 threads, bloom on, two runs each (hall: three):

| | Before | Now |
|---|---|---|
| Starting room | 28.3-29.1 | 28.3-28.5 |
| Outdoors | 24.1-24.2 | 23.9-24.0 |
| Cornell room | 16.4-16.6 | 16.3 |
| Sphere room | 32.6-33.3 | 33.3-34.0 |
| Planetarium | 10.0-10.2 | 9.7-9.8 |
| Corridor | 32.1-32.2 | 31.8-31.9 |
| Cargo bay 2 | 28.0-28.6 | 27.9-28.4 |
| Shuttle dock | 31.1-31.7 | 31.2-31.4 |
| Down the longer hall | 28.1-28.8 | 29.2-29.5 |
| In front of David | | 23.5-23.8 (F9 off: 23.7-24.0) |

The sphere room can see into the gallery from some places, and in its mirror balls, so it has 33 more things to look at. The
hall is longer and sees in too. With the old world.json, the new program's picture is the old one, pixel for pixel, in 12 of 13 views;
the dock differs by 1 step in 50 pixels when many threads share the work, and not at all with one thread (checked before the last changes to the lamps). The gallery is the same with 1, 7 and 24 threads.

> **Lesson:** a new room's lamps can cost more than all its walls. Keep their light in, and tell the rest of the house.

### 43. A tree, and light through its leaves (23 Dec 2026)

A tree on the lawn, west of the pillars, with 6,000 leaves (36,778 triangles in all, from `tools/make_tree.py`). F1 has a stop
under it, looking up at the sun. F10, and `"through"` on a model.

- **Leaves.** A leaf is a thin sheet, and each side already kept its own shadows. So light on the far side is added to the near
  side, times `"through"`, by the angle it lands at. The sky's light comes through too. It costs up to 1.4 ms a frame.
- **Shadows** on the tree are kept at its corners, leaf on leaf too, so they can't shimmer. Things you can push are left out
  of what's kept and always worked out live. Before that, a ball's shadow on the trunk went blurred when the ball stopped.
- **Pushed blocks and balls.** At rest, a model's shadow on one was read from a grid, and its edge changed as the thing stopped. Now
  those edges are traced, moving or still. And where two soft shadows overlap, they add up the same way moving as at rest.
  A block under the tree: 403 pixels changed by more than 3 when it stopped, now 7, for no extra time. (Tracing all of the block took 42 ms, not 22.)
- **Finding what a pixel sees.** Each 8 x 8 block of the screen lists once the groups of triangles it could meet, nearest first,
  and its rays only look through that list. All models use it, and the picture is the same, pixel for pixel. Blocks of 4 and 5 were slower.
- **The sun's shadow test was looking everywhere.** Its box round a model was widened by the sun's whole size, which is far
  bigger than the lawn. Now it's widened by how far the rays have spread when they get there. The tree also has a box of its
  own on the lawn, not one shared with the pillars. Same picture.
- **One mesh, not two.** Bark and leaves together are quicker to search. Each keeps its own shine.
- **From far off** a leaf is smaller than a pixel and sparkles. From 1,250 units away each pixel of the tree gets four more rays,
  coming in fully by 1,700. At 2,200 units it sparkles less than half as much. Nearer, leaf edges still do a bit: starting at 700 cost up to 7 ms.
- F1 took "outdoors" to be one place, so it would have stuck at the tree. Now it goes on from the nearest stop.

Milliseconds a frame, desktop, 24 threads, bloom on:

| | No tree | First version | Now |
|---|---|---|---|
| Outdoors | 23.5 | 27.3 | 24.5 |
| Across the lawn | 19.5 | 24.5 | 21.6 |
| Under the tree | 10.3 | 28.1 | 21.2 |
| Starting room | 28.1 | 27.9 | 28.2 |

With 3,000 leaves it's 20.3 under the tree, so fewer leaves hardly help. The other rooms are within 0.4 ms of what they were, and
look the same, to within 1 step of 255. Every view is the same with 1, 7 and 24 threads.

Balls stop at the trunk, and you slide round it.

> **Lesson:** measure before guessing. It looked like too many leaves, but a big part was old code asking about the tree where its shadow could never fall.

### 44. Changing the time of day without the lag (23 Dec 2026)

Holding , or . used to throw away every shadow of the sun's each frame. It was all traced again for each pixel, and when you let go,
everything was worked out in one go. Now it's only ever worked out where somebody looks, moving or settled:

- **Leaves:** at the triangles' corners even while the sun moves, not 24 rays for every pixel.
- **The hills' shade:** a corner of the land is worked out when a pixel first asks for it. It was all of the land, each frame, even indoors.
- **Shadow grids of the sun:** filled in 16 x 16 cells at a time, by whichever thread first needs them. The lawn has 442,400 cells, and one thread did them all while you waited.
- **Per patch, first:** which things could be in the way at all? Mostly none, and then it's all lit.
- **A model's shadow:** its 24 rays to the lamp go through the tree of boxes together (`TriangleTree::hidden`). Same answers.

| ms a frame | settled | changing, before | changing, now | worst after letting go, before | now |
|---|---|---|---|---|---|
| under the tree | 21.1 | 148 | 24 | 143 | 24 |
| outdoor stop | 24.7 | 40 | 30 to 34 | 369 | 32 |
| across the lawn | 21.8 | 39 to 47 | 29 to 32 | 368 | 30 |
| start room | 28.1 | 32.5 | 28.9 | 29 | 30 |

Settled pictures are the same as before, to the pixel, but for 50 pixels in the shuttle dock that differ by 1 step of 255.

> **Lesson:** a test that holds a key must also move the clock. The first timings looked perfect, because the sun never moved.

### 45. Rough reflections: satin metal (23 Dec 2026)

`"roughness"` on a material that reflects: 0 is a mirror, 0.3 satin. F11 shows the sharp reflection instead. See `rough.h`.

- The reflection is traced once and kept apart, with how far off what it shows is. After the tiles, it's blurred by roughness squared times
  the distance, at half size, and laid over the picture before bloom. No chance, no earlier frames, so no flicker.
- A blur step that lands past the edge of the thing takes the last pixel on it. Leaving those out made stripes.
- **Fewer rays:** a flat thing that's blurred by 9 pixels or more gets a ray for every fourth pixel each way, else every second. But not where something bright
  begins or ends: that shimmered as you walked past.
- **In another mirror** there's no blurring on the screen, so it shows a 16 x 16 picture of its surroundings, made afresh in each frame that needs it.
- Not done: brushed metal that smears one way; and F5 smoothing or a lower resolution still show the sharp one.

One satin steel ball in the sphere room shows it (material `"satin steel"`). A big satin panel was tried on the west wall too and taken off again: it spoiled the room.

| ms a frame | before | with the ball |
|---|---|---|
| sphere room, F1 | 33.8 | 36.9 |
| close to the ball | 31.5 | 35.2 |
| sphere room, from the door | 26.7 | 28.3 |

(Measured again after entry 47, with the real textures. The first figures, 35.7, 34.4 and 27.5, were taken with stand-ins.)

The panel, filling the screen, took 31.5 rough and 62.5 sharp: a big flat rough thing is much cheaper than a mirror. The other rooms take 0.1 to 0.5 ms more than before, and their pictures are the same. With the ball in view the automatic brightness goes up a little, rough or sharp.

### 46. Function keys for the features, and their technical names (23 Dec 2026)

Function keys are for what zRay shows off, and letters for the rest. Older entries here and in LIGHTING.md name the keys as they were then.

| What | Key before | Key now |
|---|---|---|
| Ambient occlusion ("corner shading") | J | F4 |
| Volumetric fog | I | F5 |
| Ray-traced reflections on and off | (V, by stepping round to 0) | F6. V still sets the bounces |
| Overexposure warning, in pink | F4 | I |
| Anti-aliasing | F5 | J |
| Shadows | F6 | Q |

New names on the same keys: F2 emissive materials, F3 global illumination (radiosity), F7 soft shadows (area lights), F9 subsurface scattering,
F10 diffuse transmission, F11 glossy reflections. F10 isn't "transmittance": that's a number, the share of light that gets through. F12 is depth of field (entry 50).

### 47. Bloom: gentler in the Cornell room (23 Dec 2026)

**Before:** the Cornell room was hazy. Only 30% of its glow came from the ceiling light. The rest was the floor and walls under it, which are lit past white themselves.

**After:** a material can say how much it glows, `"bloom"`: 1 is as usual, 0 is not at all. The room's light (`"glow panel"`) and its walls, floor, ceiling and blocks (`"Cornell matte"`) have 0.3.
The haze is a third of what it was, for 0.2 ms a frame there. (At first it took 0.8: how much each pixel
glows was noted for all of them. Now it's only for those past white, as nothing else can glow.) The lamp, and the light it gives, are the same.

Seen in a mirror, a thing glows as usual. Other rooms, and everything with bloom off, are the same to the pixel.

> **Lesson:** run the picture tests from the zRay folder. From another one the textures and models aren't found, and stand-ins are drawn without a word: the first check of entry 45 was done
> without the tree or David. Done again properly, it passed.

### 48. The Cornell room's blocks turned a little more (23 Dec 2026)

Both blocks are turned 15 degrees on the spot, in opposite directions, so you see a side of each that faces a coloured wall: red light on the tall one, green on the short one.
Only their numbers in `world.json` changed. From the F1 stop: 18.8 ms a frame before, 18.2 after, so no slower.

### 49. Outdoors: cliffs, the Khazneh and a desert floor (23 Dec 2026)

**Before:** the rooms were under a grassy hill you could walk up, with a stone front round the way in, and the planetarium's dome stuck out of the top.

**After:** a wall of rugged rock, about 3,800 units high (60 m), that nothing can walk or roll up (`cliff.h`). Round the way in the front of the Khazneh at Petra is carved in it, and 650 broken rocks lie
about on sand (`khazneh.h`, `rock.h`). All of it is worked out when the world loads: no model or picture files. The outside dome is gone. It's 2 pm there instead of 3:30, or the front is in the shade.
In `world.json`, `"hill"` has `"cliff"`: `high`; `flat`, where the rock is flat behind the front; `tone`, its colour; `rocks`, how many; and `clear`, boxes where no rock may lie. Without `"cliff"` you get the hill, the same to the pixel.

| ms a frame, best of two runs | Hill | Cliff |
|---|---|---|
| Looking up at it | 14.4 | 25.3 |
| In front of the way in | 19.7 | 28.1 |
| From far back | 20.6 | 28.1 |
| F1 "outdoors" | 24.8 | 30.0 |
| Under the tree | 21.7 | 24.6 |
| West Hall | 29.8 | 30.0 |

It began at about 60 looking up. What helped: the rock's colour and relief kept together in memory, keeping each tile's list of nearby triangles, a short path for rock that only the sun and sky light, and working out every other pixel of rock from the four round it, except where they differ.

> **Lesson:** switching a step off shows what it costs only if nothing else goes with it. Without the relief the light changed too, and for a while the texture got the blame for the sunlight's cost.

### 50. Depth of field (23 Dec 2026)

**Before:** everything was equally sharp, however near or far.

**After:** F12 goes from off to 0.2, 0.4 and off again: what's in the middle of the view is sharp, and nearer and further things go soft (`focus.h`). It's done on the finished picture, before bloom: each pixel spreads by the lens's opening x how big things look x the difference in 1 / distance, as in a real lens. What's further only takes from what's at least as far out of focus, so nothing sharp leaks out; what's nearer spreads over what's behind it. Only the distance in focus changes over time: it slides there in about a quarter of a second. `"focus"` in `world.json`: `"apertures"` are the steps of F12, each half the lens's opening (- and = change it as you go, until the next F12), `"most"` the widest blur in pixels.

| ms a frame, best of three runs | Off | On (0.4) |
|---|---|---|
| F1 "outdoors" | 30.3 | 31.8 |
| Facing the Khazneh, by a pillar | 30.9 | 31.6 |
| Looking up at the cliffs | 24.7 | 25.2 |
| Close to a pillar | 29.0 | 30.0 |
| Under the tree | 25.0 | 26.4 |
| Start room | 30.0 | 30.9 |

- The first try had an aperture of 1.5. By the height of your eyes that's a lens nearly 5 cm wide, and it made everything look like a model of a tiny world. 0.4 is about 13 mm, as in a photo.
- It focuses on the middle one of the distances in a small patch, not on one point, so leaves going past don't make it jump; and never on an average, which is where nothing is.
- Mirrors and glass are in focus where their surface is, not what they show.

> **Lesson:** a lens is in focus on a flat plane. Measured along each ray instead, the edges of a wall you're facing go soft, and that looks like a miniature too.

### 51. Rocks in the tree's shade are always shaded (23 Dec 2026)

**Before:** on about half of all starts, the rocks near the foot of the tree missed its shadow. The list of things that shade the land leaves out anything over a million square units, and that asked how wide the tree was.
A model never sets that, so the answer was whatever was in memory, and sometimes it was huge.

**After:** everything in `ZRay_Object` starts at a set value. The same picture came out of 18 starts out of 18, in both views tried; before, 9 starts gave two different ones.
Other views are the same to the pixel, except the shuttle dock, which varies by one brightness step from start to start and did so before the cliffs as well. Ms a frame, before and after: F1 "outdoors" 30.0 and 30.2, West Hall 30.1 and 30.1, beside those rocks 32.4 and 33.5.

### 52. A longer West Hall, with a plaque by each room (23 Dec 2026)

**Before:** the West Hall had two rooms on one side and the sphere room's doorway straight across from David's. Cargo bay 2 stood where the hall needed to grow.

**After:**
- Cargo bay 2 is turned half way round and stands to the right of the shuttle dock. Every one of its parts went through the same half turn, with the doors, buttons, krill, flippers and the lift's stop.
- The hall is 1,700 long. The Cornell room, David, then a third room for splitting light, each 520 from the last. The third is empty and roped off.
- The sphere room and everything past it moved 920 west, so its doorway is on the right after the third room, facing no other.
- A plaque before each room says what it shows and which keys to press (`plaque.h`: drawn by the program, letters and all).

Outdoors, the Cornell room and David are the same to the pixel. Cargo bay 2 differs a little, as the light through the water depends on where in the world it falls.

| ms a frame, best of three | Before | After |
|---|---|---|
| Starting room | 28.7 | 28.7 |
| Cornell room | 16.0 | 14.0 |
| David | 22.4 | 19.7 |
| West Hall, looking down it | 23.0 | 22.6 |
| Sphere room | 35.4 | 35.6 |
| Cargo bay 2 | 27.7 | 27.5 |
| Shuttle dock | 32.0 | 31.7 |
| At the rope | | 24.3 |

> **Lesson:** what's in a room's box is kept ready by every room that can see it. The rope first counted as part of the hall, and that alone made the starting room 1.4 ms slower; as part of its own room it costs nothing there.

### 53. Prisms, lenses, and light split into colours (23 Dec 2026)

Glass can have a `"dispersion"`, and there are two new shapes (`"type": 8`, see `optic.h`): `"prism"` and `"lens"`. Key 1 turns the colours off.
`tools/make_prism.py` puts a prism, a glowing slit and a lens with a chart into a world, each where you say. They have a room of their own (entry 55).

- **Exact shapes.** A prism is where five flat faces' insides overlap, a lens where two big balls and a cylinder do. No triangles, so a lens has a true focus. Rays that meet a face too slantwise bounce back in.
- **Bands.** A ray into glass with a dispersion is followed as 8, each with its own index, and each counts for its own share of red, green and blue. The shares add up to 1, so white stays white. With 3 the slit shows as three separate stripes. A ray that's already one band isn't split again.
- **A shortlist for rays that go together.** Each patch of the screen works out once which surfaces its rays through the glass could meet: about 6, not all of them. Same picture, and it helps the glass ball too.
- **Lighting is what costs.** Every band finds what it hits, or it could step over the slit. But where bands next to each other land on one plain wall, only the first and last are lit, and the middle one if those differ. If a patch sees one plain wall and nothing can be in front of it, the bands between aren't followed at all.

Milliseconds a frame, desktop, 24 threads:

| | Plain glass | 3 bands | 8, first version | 8 now |
|---|---|---|---|---|
| Prism, from its stop | 25.2 | 30.4 | over 46 | 38.6 |
| Lens, from its stop | 27.9 | 34.8 | over 56 | 43.1 |
| Prism filling the screen | 59.1 | 96.7 | over 229 | 148.3 |
| Lens filling the screen | 57.2 | 95.3 | over 215 | 142.2 |
| Turned away from them | 22.7 | 22.8 | | 22.7 |

"First version" is after the shortlist; before it, 3 bands took 156 with the prism filling the screen. Beside the glass ball it's 35.2 before and 32.7 now; the start room 29.9 and 30.7. Twelve views without the exhibit are the same to the pixel, and 1 thread gives the same prism and lens as 24.

- No light is thrown on a wall: that has to be followed from the lamp, not the eye. Prisms and lenses cast no shadow. Lenses that curve inwards aren't there yet.

> **Lesson:** tracing only red and blue and blending between them would be quicker, but both can land on black wall with the slit between them.

### 54. The prism and lens: smoother, clearer and faster (23 Dec 2026)

- **Smooth colours.** Where two bands next to each other see different things, it's worked out exactly how far between them the edge is, and each counts for its side of it. So the rainbow fades instead of going in steps. A thin bright thing that falls right between two bands is found from its shape, and one more ray gives its colour. With that, 6 bands look like 16, so it's 6 now, not 8.
- **Edges you can see.** `"edge"` on a prism's material: how bright its ground edges look. It's a fixed brightness, not worked out from the lamps.
- **Fog once, not once for each band.** It's worked out for the middle band and serves for the others where they hit the same thing or go as far. And whether rays start inside the hill, or can meet a room with clear air, is asked once for a whole layer. That helps every reflection.
- **The faint reflection** on a prism or lens is traced for every second pixel each way.
- **The shortcut for plain walls** never ran: the slit counted as in the way of the whole wall, and so did the prism the rays had just left. Now it goes by where the rays cross each thing.

Milliseconds a frame:

| | Plain glass, before | now | Colours, before | now |
|---|---|---|---|---|
| Prism, from its stop | 25.2 | 23.5 | 38.6 | 32.8 |
| Lens, from its stop | 27.9 | 27.0 | 43.1 | 36.8 |
| Prism filling the screen | 59.1 | 46.2 | 148.3 | 93.0 |
| Lens filling the screen | 57.2 | 50.7 | 142.2 | 114.7 |

It stays under 45 from about 65 units from the prism's middle and 60 from the lens's. Beside the glass ball: 35.0 in main, 31.5 here. Start room 29.8 and 29.9, outdoors 30.2 and 30.6.
Twelve views without the exhibit are still the same to the pixel, and 1 thread gives the same as 24.

> **Lesson:** count how often a shortcut is taken. This one was in, tested and right, and never once used.

### 55. The room for splitting light (23 Dec 2026)

The third room of the West Hall has the prism, the slit and the lens (`tools/make_prism.py` puts them there, and only touches its own lines of `world.json`). Its walls are near-black like David's, with a small dim lamp for the bright panel. F1 stops there.

- **The rail** keeps you 83 from the middle of the prism and the lens. At 68, as first tried, the prism took 49 to 54 ms.
- Every other room is the same to the pixel, or one step in 255 off where less light comes back out of the third room. Shiny balls in the sphere room show the hall through the doorway, so there it's more. 1 thread gives the same as 24, except where the film was playing in view, and the dock, which varies by one step between starts anyway.

| ms a frame, better of two | Before | After | Colours off |
|---|---|---|---|
| Starting room | 30.1 | 30.6 | |
| West Hall, looking west | 37.9 | 37.2 | |
| Cornell room | 15.3 | 15.8 | |
| David | 21.4 | 21.3 | |
| Sphere room | 38.6 | 36.4 | |
| Prism, from its F1 stop | | 38.5 | 27.8 |
| Prism, at the rail | | 40.5 | 28.6 |
| Lens, at the rail | | 40.8 | 32.4 |

### 56. Sunbeams (23 Dec 2026)

With the fog at x2 or x4 (F5), the tree, the land and the cliffs cut beams out of the sunlit haze outdoors (`beams.h`). At x1 nothing changes: the air's too clear to see them in.

- **A picture from the sun's side.** Walls and balls cut exact shadows out of the fog, but a tree has too many leaves for that. So there are two pictures, 512 x 512, of how near to the sun the first thing is: a fine one over the tree and a coarse one over the land. A point in the air is in shade if it's further from the sun than that.
- **Steps, but no noise.** Each ray goes through the pictures in steps that are always the same distances from the eye, 16 at a time. The first and last count for as much of them as the ray covers, so nothing jumps as you move. Only what's left between the exact shadows is stepped through, so nothing is taken off twice.
- **Mist is brighter towards the sun**, as real mist is: `"glare"` in the world's `"sky"`, 0.45 at x4 and less at x2. Over all directions it adds nothing. 0 or none at all means no beams.
- **The sky** has its own haze already, so only the difference is put on it.
- **While the sun moves** the two pictures take turns, one a frame. Making both every frame took 12 ms.

| ms a frame at 8:00, better of two | Before, x1 | Now, x1 | Now, x4 |
|---|---|---|---|
| Starting room | 30.2 | 30.3 | 30.4 |
| Outdoors, from its F1 stop | 28.5 | 28.6 | 29.9 |
| Facing the sun, by the cliff | 25.9 | 25.8 | 30.1 |
| Under the tree | 25.5 | 25.1 | 29.7 |
| Across the sand | 28.7 | 28.6 | 30.1 |

While , or . is held outdoors at x4 it's 42 to 45, against 33 to 38 at x1. Of 23 views, all are the same to the pixel at x1 and with fog off, and those indoors at x4 too, but for the dock, which varies by one step anyway. 1 thread gives the same as 24. Walking sideways, pixels change no more unevenly with beams than without.

### 57. A clean edge round the way in (23 Dec 2026)

A thin line of sky showed all round the way in: the carved frame stopped 2 short of the tunnel's sides, and 1 in front of its end.

- The frame's inside is now flush with the tunnel's walls (0.02 clear of them) and reaches 2 back behind their ends, so there's no gap to see through.
- The glowing strip along the foot of the walls fades out towards the way in, by the same rule as the daylight there, where it used to stop dead at the edge.
- The tree and the starting room are the same to the pixel. Close to the way in the whole picture can be a little brighter, because auto-exposure no longer meters the line of sky.

| ms a frame, better of two | Before | After |
|---|---|---|
| Just outside the way in | 27.3 | 27.2 |
| Outdoors | 31.0 | 31.3 |
| In the tunnel, looking out | 20.7 | 20.6 |

### 58. The planetarium's film is heard all along the West Hall (23 Dec 2026)

Its sound stopped as you walked into the marble David or the splitting light room. A film only plays in the rooms `world.json` lists for it, and those two weren't listed. The Cornell room was, but it was past the distance where the sound ends (1700) once the hall grew.

- `"heard"` now lists every room off the hall and the hall's east end, and the sound ends at 2400. It fades as you go: 0.40 at the sphere room's doorway, 0.20 to 0.09 in the splitting light room, 0.08 by David, 0.01 in the Cornell room.
- **It costs a little where the film used to be paused**, as it's decoded while it's heard.

| ms a frame, better of two | Before | After |
|---|---|---|
| Starting room (not heard) | 30.3 | 30.1 |
| Cornell room | 15.1 | 13.5 |
| David | 21.0 | 21.9 |
| Prism, from its F1 stop | 38.3 | 40.5 |

> **Lesson:** a new room has to be added to the film's list, or its sound stops at the door.

### 59. The keys count up along the West Hall (23 Dec 2026)

The plaques listed keys out of order, and some twice. Now each room carries on from the last, and a key is on one plaque only.

| Room | Keys |
|---|---|
| Cornell | F2 emissive materials, F3 global illumination, F4 ambient occlusion, F5 volumetric fog |
| David | F6 soft shadows (was F7), F7 subsurface scattering (was F9) |
| Splitting light | F8 chromatic dispersion (was 1), F9 bloom (was F8) |

F1 and F10 to F12 are as they were. Ray-traced reflections on and off went from F6 to 1; V still sets how many bounces. Older entries here give the keys as they were then.
Tested: every key on a plaque changes the picture in its room, and pressing it round again brings the same picture back.

### 60. No lag when a ball starts or stops (23 Dec 2026)

A ball that woke or came to rest threw away every kept lamp shadow within reach. Each was then redone a whole wall at a time by one thread while the
frame waited. Brushing a ball as you walked up was enough, and the stall when it stopped often came as you turned. The rope barrier's 27 cylinders made it worse.

- **All kept shadows are filled in 16 x 16 cells at a time**, as they're seen, as the sun's already were (entry 44). Now that goes for the lamps, and for cylinders too, so the whole-wall version is gone.
- **A ball or block clears only the patches it could shade** (`forget_near`), by the same test that picks what could be in a patch's way.

| Beside the silver ball, ms | Before | After |
|---|---|---|
| Usual frame | 58 | 59 |
| Slowest frames as it starts and stops | 103, 99 | 67, 64 |
| Slowest frame turning to a wall not seen yet | 77 | 63 |

Of 16 views, 11 are the same to the pixel and 5 differ by 1 step of 255. What's kept after a ball stops matches working it all out afresh, to 1 step.
Steady speed is the same but for noise. Not changed: right beside a big mirror ball a frame takes about 55 ms, against 19 looking away.
