
# zray : Can you Z the Rays?

I worked on the first iteration of this ray-tracer in 2002 with the naive idea that
I could make it run in real time. Well it never ran in real time but it was a fun
project and was happy with the results. 
There is no GPU here this is all raw CPU power just like the good old days :)

Roll on 2025 and I'm revisiting this and other old projects, getting them running
again, doing some refactoring, and generally correcting my 22-year-old self's coding blunders.

**New in December 2026:** soft shadows, reflections, fog, a sky and a hill to climb, still all worked out on the CPU.
See [CHANGES.md](CHANGES.md). The version described below is the git tag `original`.

Click image to see video.
[![Watch the video](https://img.youtube.com/vi/65w-QslQVMg/maxresdefault.jpg)](https://youtu.be/65w-QslQVMg)

Because I was going for speed ZRay is not a full blown ray-tracer, and many sacrifices were made.
There is no recursion of rays (except lighting) that would provide features like reflection 
or refraction. Once a ray from the observer hits a surface, I simply check that point against
every light in the scene (10 in the demo) and calculate the colour using Lambert's cosine law.
Every pixel is rendered in the same way.

The demo scene consists of 34 planes and a single sphere (panda ball). 

My dev machine has an AMD Ryzen 9 3900X with 12 cores (it's about 5 years old now). With default
6 threads @720p I'm getting about 52fps but that's rendering 1/3 of the area. With subdivision = 1 
(press Z twice) and default 24 threads, I can get 14fps, with CPU utilization at 90% BLISTERING!
Still that's a large improvement on the several seconds it used to take on a single core.

I doubt anyone is doing this on the CPU when these types of calculations are perfect for modern GPU's
NIVIDIA OPTIX (CUDA only) or Vulkan Ray Tracing Extensions for 
example, neither of which I have really looked at much.


# Sharing it #

`tools\package.ps1` builds it and puts everything it needs in a folder and a zip (`..\share\zRay.zip`): the program, SDL and FFmpeg's DLLs, world.json, the models, the textures and the dome's video. Unzip it anywhere and run zRay.exe; nothing to install. The textures and video aren't in this repository, so it has to be run where they are.

# Controls #

| Input | Action |
|---|---|
| Click in the window | Capture the mouse and look around with it |
| Esc | Release the mouse (so does switching to another window) |
| Left click | With the mouse captured, looking at something you can use (a dot shows in the middle of the view): use it |
| Hold the left button | With the mouse captured: take hold of the ball or block in the middle of the view, if it's near, and pull it about. Let go and it stays (a ball rolls on) |
| W A S D (or arrow keys) | Forward, strafe left, back, strafe right |
| Shift / Ctrl | Move faster / slower |
| Y / H | Look down / up |
| [ / ] | Mouse sensitivity |
| , / . | Hold to move the time of day back / on (needs a sky) |
| Tab | Show or hide the settings panel: every key, what it does and what it's set to |
| Alt+Enter | Full screen, or back to a window. The picture is stretched: zray still draws the same number of pixels, so it's no slower |

The function keys are for the features:

| Key | Feature |
|---|---|
| F1 | Jump to the next place: the starting room, outdoors, the tree, the Cornell room, the marble David, the sphere room, the planetarium, the starship corridor, cargo bay 2, the shuttle dock, and round again (the list is `"places"` in `world.json`) |
| F2 | Emissive materials: things that glow and light what's near them, such as the vending machine and the neon sign |
| F3 | Global illumination (radiosity): light that has bounced from wall to wall, worked out at the start |
| F4 | Ambient occlusion: corners get less light |
| F5 | Volumetric fog: x1, x2, x4, off. Outdoors, x2 and x4 show sunbeams through the tree and past the cliffs |
| F6 | Soft shadows (area lights): lamp size 0 (hard), 1, 2, 4 |
| F7 | Subsurface scattering: light soaks into marble (see "Marble, wax and skin" below) |
| F8 | Chromatic dispersion: glass with a `"dispersion"` splits light into colours, 6 bands from red to violet, blended. It's how much more the glass bends blue than red: 0.01 is window glass, 0.03 to 0.05 heavy flint |
| F9 | Bloom: a soft glow round anything brighter than white (`"bloom": { "strength": 1.0 }` in `world.json`; `"bloom": 0.3` in a material makes that material glow less) |
| F10 | Diffuse transmission: light shines through leaves (see "Trees and leaves" below) |
| F11 | Glossy reflections, as on satin metal (off: sharp ones). `"roughness"` in a material sets how rough: 0 to 1, 0.3 is satin |
| F12 | Depth of field: off, 0.2, 0.4 and off again. Sharp where you look, soft nearer and further. - and = change the strength while it's on. `"focus"` in `world.json`: `"apertures"` are the strengths (half the lens's opening), `"most"` the widest blur in pixels |
| 1 | Ray-traced reflections on and off. V sets how many bounces |

Letters are for everything else:

| Key | Setting |
|---|---|
| L, Q | Lighting, shadows |
| E | Ambient light: a soft light from all round. F3 and F4 do nothing without it |
| K | Draw the lamps |
| T, B, G | Texture mapping, normal mapping (bumps), specular highlights (see [MATERIALS.md](MATERIALS.md)) |
| U | Glass sphere |
| V | Reflection depth: the most bounces, 0 to 8 |
| F | Full-resolution reflections (slower) |
| J | Anti-aliasing (slow) |
| C | Shadow cache |
| Z / X | Finer / coarser pixel step |
| N / M | Fewer / more threads (starts with all the processor can run) |
| I | Overexposure warning: show what's far too bright in pink |
| O / P | Focal length |
| R | Reset the best render time |


# Adding your own models #

1. In Blender, use File > Export > glTF 2.0 and keep the format as "glTF Binary (.glb)". `.gltf` and `.obj` files work too.
2. Put the file in the `models` folder, next to `world.json`.
3. Add a line to the `"models"` list in `world.json`, and start zray again:

```json
"models": [
	{ "file": "plant.glb", "s": [ -3867, 100, 1377 ], "size": 115, "turn": 200 },
	{ "file": "chair.glb", "s": [ 0, 100, 0 ], "size": 90 }
],
```

| Setting | What it does |
|---|---|
| `file` | The file's name in `models` |
| `s` | Where the middle of its underside goes. The second number is the height, and floors are at 100 |
| `size` | Its longest side, whatever size it was made. Your eyes are 100 above the floor. 100 if left out |
| `turn` | The way its front faces, in degrees: 0 is north, 180 south. 180 if left out |
| `colour` | Tints it, as red, green and blue from 0 to 1: `[1, 0.6, 0.3]` is orange |
| `material` | Gives it a finish from the list of materials, such as `"gold"`. It keeps its own colours |
| `smooth` | Rounds off edges that turn less than this many degrees. Without it the model's own shading is used |
| `shades` | `false` means it throws no shadow, which is faster |
| `most` | The most triangles to accept: 200,000 if left out |
| `through` | Light on the far side of its thin sheets (leaves, flags) shines through: how much red, green and blue. See "Trees and leaves" |
| `trunk` | `true` for a tree: things you push only bump into its trunk, and it's drawn faster and smoother from far off |

Colours, pictures, cut-out holes and plain shiny or metal surfaces come across. Not yet: see-through glass (it's drawn
solid), bump and shine pictures, painted corners, and movement. If a file can't be used, zray says why at the bottom of the
screen and carries on without it. If a part looks much too dark, it's probably inside out: in Blender, select it all in Edit
Mode and use Mesh > Normals > Recalculate Outside.

The `models` folder isn't in this repository. `python tools/make_plant.py` makes the plant that stands in the shuttle dock,
and `python tools/make_tree.py` (it needs numpy) the tree outdoors.

# Trees and leaves #

A leaf with the sun behind it glows yellow-green. Any model with thin sheets can do this: give it `"through"`, as the tree in
`world.json` has. `[1.9, 1.75, 0.55]` lets through more red and green than blue, against the leaf's own colour. `[0, 0, 0]`, or
leaving it out, is off. Leaves in another leaf's shadow get no sun. F10 switches it off everywhere.

`python tools/make_tree.py 3000` grows the tree with 3,000 leaves, not 6,000.

# Marble, wax and skin #

Light goes a little way into marble and comes out somewhere else, so shadows have soft edges and thin parts glow with a lamp
behind them. Any model from a file can have it: give it a finish that has `"scatter"`, as `"marble bust"` in `world.json` does.

| Setting | What it does |
|---|---|
| `scatter` | How far the light goes: 1 is true to life, 0 is off. David has 10, as real marble at his size would hardly show it. 16 starts to look like wax |
| `scattering`, `absorbing` | How much red, green and blue is turned aside, and lost, in each millimetre. Marble if left out |

It's worked out when zray starts, and again at once if a lamp moves, so it costs nothing while you walk about. F7 switches it off.

A lamp in `world.json` can have `"stays in room": true`. Use it for a spotlight that points away from its room's door: the other
rooms then don't have to look for its light.

# Changes #

Now only using C++ standard libraries so it should be portable but I've only built it on windows.

It has now been ported from DirectDraw to [SDL3](https://github.com/libsdl-org/SDL).
SDL is providing us a screen buffer to draw pixels into, and keyboard interaction.

Added multithreading support. The rendering is now divided between threads. The number of threads
is selectable by the user at run time using the n & m keys.

Added spheres that were previously not implemented.

Fixed cross-product implementation that saw the x and z axes reversed. Normal orientation is now... normal.

Creation of vector, colour, camera and other data structures and generally more consistent use
of data types.

Whole bunch of refactoring, comments.


# Credits #

The models made by other people, and their licences, are in [CREDITS.md](CREDITS.md).

# Issues #


I know about these issues.

Every now and then you may receive a page fault when exiting the app. I have a feeling this is due to
how I'm trying to interrupt the running threads.

The shadowing does not currently do a check for ray-length bounds so you can get shadows on surfaces where they don't belong.

Another problem with the shadowing is the main light above the spinning cube does not cast a shadow?

The x64 executable download is being flagged by Chrome as having a virus??? It's not but you have been warned.


# What's next? #

Probably nothing! aside from a little tinkering.


# Download and Install #

Follow the link to download the working demo, includes X64 binary's and required
assets. Just extract files to a folder and run the executable.
[x64 downloaded here](https://204am.com/downloads/zray_2025.zip) md5:6f67ec2549c2a57d3d52547a4434dcdc
NOTE: The x64 executable download is being flagged by Chrome as being a virus??? It's not but you have been warned.


[textures only](https://204am.com/downloads/zray_textures.zip) md5:96b55dae3665763abd403103b252607b

This project requires the Microsoft Visual C++ Redistributable [downloaded here](https://learn.microsoft.com/en-us/cpp/windows/latest-supported-vc-redist?view=msvc-170) 

# Controls # 

keyboard controls and current settings are listed in a panel (Tab shows or hides it).


- Use W A S D (or the arrow keys) to move around, and click to look with the mouse.
- hold left shift (fast) or crtl (slow) movement.
- Y, H : To look up and down.
- The full list is under "Controls" near the top.



# Compiling #

The project is built with Visual Studio 2022, and depends on [SDL3](https://github.com/libsdl-org/SDL).

The visual studio project assumes you have put this in C:\Libs\SDL\.

Follow the SDL docs\README.visualc.md for build instructions.

Add C:\Libs\SDL\VisualC\x64\Release to your environment variables or copy the 
SDL3.dll to the project folder either works.

Optional: video on the planetarium's dome. If [FFmpeg](https://github.com/BtbN/FFmpeg-Builds/releases)
(a win64 lgpl-shared build) is in C:\Libs\ffmpeg, with Visual Studio import libraries made from its .def files
into C:\Libs\ffmpeg\lib-msvc (for each DLL: `lib /machine:x64 /def:avformat-63.def /name:avformat-63.dll
/out:..\lib-msvc\avformat.lib`, run in C:\Libs\ffmpeg\lib), the dome plays the video file named in world.json
("dome", "video"), with its sound. Without FFmpeg it builds and runs as before, with stars on the dome. FFmpeg's
DLLs are only loaded when a video plays, from next to the program or C:\Libs\ffmpeg\bin. The video itself isn't
part of the repository.

Assuming it can find both of those my project "should" build and run just fine.


# Release # 

After doing a release build you just need to ship the executable with the release
build of C:\Libs\SDL\VisualC\x64\Release\SDL3.dll and the assets folder.


## The assets folder ##
Contains the textures for the demo. I found these online and have no idea where 
I got them now, if they are yours I'll take them down on request.


## The docs folder ##

The original source code for this project.


# Contact # 

I can be contacted at davez@204am.com
