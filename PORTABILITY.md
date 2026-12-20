# Building and running elsewhere

zray draws everything on the CPU. It uses SDL3 for the window, the keys and mouse, and getting the finished picture on
screen. It has no shaders and no GPU code.

## Processors

The speed-up that tests 8 surfaces at once (OPT 9) uses AVX2, which only Intel and AMD chips have, and not the oldest
ones. It's checked for at start-up:

* **AVX2 there:** the functions marked `ZRAY_FN` use it.
* **No AVX2, or an ARM chip (Apple, Snapdragon, Raspberry Pi):** the plain loops run instead.

The picture is the same either way, bit for bit, except in mirrors. There the plain loops work out every pixel and the AVX2
path fills some in, so a few faint reflections differ slightly ([OPTIMIZATIONS.md](OPTIMIZATIONS.md), change 11).

**Cost on the laptop** (start view, 16 threads, ms per frame, best of 5):

| Build | ms |
|---|---|
| Everything compiled for AVX2 (as it was) | 34.1 |
| One program for any processor (now) | 35.5 |
| The same program with AVX2 switched off | 39.2 |

If it only has to run on your own machine, add `/arch:AVX2` (Visual Studio) or `-mavx2` (GCC, Clang) to get the 4% back.
ARM has its own version of these instructions, NEON, which zray doesn't use yet.

## Building

* **Visual Studio:** `Ray_2025.vcxproj`.
* **Anything else:** `CMakeLists.txt`, with a C++20 compiler that has `<format>` (GCC 13 or Clang 17 and up) and SDL3.

| Where | Checked? |
|---|---|
| Windows x64, Visual Studio project | Builds and runs |
| Windows x64, CMake | Builds |
| Windows ARM64 | Compiles, so the non-Intel path is sound. Not linked or run: the ARM libraries and an ARM machine are missing here |
| Linux, macOS | **Not tried yet**: no compiler for them on this laptop |

## Putting the frame on screen

* The finished picture is stored in the byte order `SDL_PIXELFORMAT_BGRX32`. Windows' graphics driver takes that as it
  is. In the old order SDL converted every pixel of every frame: 0.67 ms to upload one, and 0.55 ms now.
* Between frames the main thread used to check the clock non-stop, keeping a core busy. Now it sleeps. The frame rate
  didn't change measurably, because all the other threads are the bottleneck, but it saves power.

> **Lesson:** this wasn't where the time was going. Rendering takes about 35 ms and displaying about 1 ms, and they
> happen at the same time, so no display trick could help much. It was worth doing for tidiness, not speed.
