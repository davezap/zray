# What each feature costs

A running table, in milliseconds per frame on the laptop. **Plus means it makes the frame slower, minus means faster.**
Each row is the full picture with the feature on, compared with the same picture with only that feature off.

| Feature | Start, 1 light | Start, 10 lights | Mirror, 1 light | Mirror, 10 lights | Start, 1 light, 1 thread | Measured |
|---|---|---|---|---|---|---|
| Shadows, soft (S) | +9.6 (+49%) | +44.4 (+125%) | +8.9 (+43%) | +50.1 (+125%) | +69.6 (+41%) | 19 Dec 2026, `7437886` |
| Softness alone: soft against hard (D) | +5.2 (+22%) | +13.0 (+19%) | +4.6 (+18%) | +17.3 (+24%) | +22.3 (+10%) | 19 Dec 2026, `7437886` |
| Lamps 4 times bigger (D) | -0.4 (-1%) | +17.8 (+22%) | -0.7 (-2%) | +13.1 (+15%) | +10.0 (+4%) | 19 Dec 2026, `7437886` |
| Shadow cache (C) | +0.6 (+2%) | -21.8 (-21%) | +2.1 (+8%) | -24.6 (-21%) | -2.0 (-1%) | 19 Dec 2026, `7437886` |
| Highlights (G) | -0.6 (-2%) | -2.3 (-3%) | +0.9 (+3%) | +1.4 (+2%) | +4.5 (+2%) | 19 Dec 2026, `7437886` |
| Bumps (B) | +1.3 (+5%) | +0.8 (+1%) | +3.7 (+14%) | +4.7 (+5%) | +2.4 (+1%) | 19 Dec 2026, `7437886` |
| Reflections, 2 bounces (V) | +6.1 (+27%) | +9.9 (+14%) | +7.1 (+32%) | +30.3 (+50%) | +42.4 (+22%) | 19 Dec 2026, `7437886` |
| 8 bounces instead of 2 (V) | +1.1 (+4%) | +5.1 (+6%) | +1.1 (+4%) | +1.0 (+1%) | +17.4 (+7%) | 19 Dec 2026, `7437886` |
| Half-detail faint reflections (F) | -5.3 (-15%) | -21.0 (-21%) | -2.1 (-7%) | -4.7 (-5%) | -53.1 (-18%) | 19 Dec 2026, `7437886` |

**The starting lights changed on 19 Dec 2026.** The table above uses the old start, with only light 1 (the one that moves
with you). The world now starts with lights 5 and 6 on and light 1 off. Two lights cost more than one. Full picture, ms
per frame, best of 3:

| | Start, 16 threads | Start, 1 thread | Mirror, 16 threads | Mirror, 1 thread |
|---|---|---|---|---|
| Light 1 only (old) | 28.8 | 212.7 | 27.3 | 264.0 |
| Lights 5 and 6 (new) | 33.2 | 313.2 | 35.0 | 299.2 |

**Added since, with lights 5 and 6** (ms per frame, 19 Dec 2026):

| Feature | Start, 16 threads | Mirror, 16 threads | Start, 1 thread | Mirror, 1 thread |
|---|---|---|---|---|
| Ambient light (E) | +0.4 (+1%) | -0.7 (-2%) | -3.5 (-1%) | -4.5 (-1%) |
| Corner shading (J) | +2.1 (+6%) | +5.9 (+16%) | +36.0 (+11%) | +35.0 (+10%) |
| Glass ball (U) | +4.4 (+11%) | +3.2 (+7%) | +31.7 (+8%) | +26.1 (+7%) |
| Fog (I) | +10.2 (+22%) | +16.7 (+35%) | +144.3 (+34%) | +76.3 (+18%) |

The glass ball costs more the more of the view it fills: +20.3 ms (+44%) when it covers about a fifth of it.
Corner shading also adds about 0.6 seconds to start-up.

**The hill, the tunnel and everything outside** (ms per frame, 16 threads, with fog):

| Room | Corridor | Tunnel | Outside | Hillside |
|---|---|---|---|---|
| 66.9 (about +2 against before, side by side) | 43.9 | 46.8 | 42.2 | 45.2 |

See [LIGHTING.md](LIGHTING.md), entry 7.

**After the speed round of 20 Dec 2026** the same views take:

| Room | Corridor | Tunnel | Outside | Hillside | Facing the mirror |
|---|---|---|---|---|---|
| 39.9 | 28.5 | 30.4 | 31.1 | 44.0 | 43.9 |

Fog now adds about 10 ms in the room and 13 ms facing the mirror. See [OPTIMIZATIONS.md](OPTIMIZATIONS.md), change 11.
The per-feature tables above are from before it.

**Glowing things (F2)**, on the **desktop PC** (Ryzen 9 3900X, 24 threads, no window, best of 3, 20 Dec 2026, ms per frame).
One lamp in front of the vending machine:

| | Start | Facing the machine |
|---|---|---|
| Off | 20.9 | 24.2 |
| On | 23.3 (+11%) | 27.1 (+12%) |

The glow itself is about half of that at the start view and nearly nothing at the machine. The rest is the lamp.
With the **neon sign** and its two lamps as well:

| | Start | Machine | Wall mirror | Corridor | Sign close up | Junction | Outside |
|---|---|---|---|---|---|---|---|
| All glow off | 20.9 | 24.2 | 24.3 | 15.5 | 15.6 | 15.8 | 17.0 |
| All glow on | 23.9 (+14%) | 27.7 (+14%) | 25.5 (+5%) | 17.5 (+13%) | 18.5 (+19%) | 18.0 (+14%) | 17.2 (+1%) |
**The sign in real tubes**, against the version before anything glowed (same PC, best of 6, ms per frame):

| | Start | Corridor | Sign, head on | Junction | Close up | Along the wall |
|---|---|---|---|---|---|---|
| Before any glow | 20.3 | 15.2 | 15.4 | 15.6 | 14.6 | 15.3 |
| Tubes, unlit (F2) | 20.7 | 15.7 | 17.0 | 17.1 | 17.9 | 19.4 |
| Tubes, lit | 24.0 | 17.6 | 18.8 | 18.9 | 19.3 | 21.1 |

Looking along the wall costs the most, because more tubes could be in the way. A quick test for tubes wholly to one side
of the ray brought that down from 26.6.
**Bounced light (F3)**, against the version just before it (same PC, average of two runs taken in turn, ms per frame). The PC was
running about 10% slower than for the table above, so only compare within this one:

| | Start | Machine | Mirror | Corridor | Sign, head on | Junction | Outside |
|---|---|---|---|---|---|---|---|
| Before | 27.3 | 31.5 | 28.8 | 19.9 | 21.1 | 21.4 | 19.5 |
| Off | 26.4 | 30.5 | 28.0 | 18.4 | 19.6 | 19.7 | 19.2 |
| On | 27.8 | 31.7 | 28.8 | 18.9 | 20.4 | 20.7 | 19.0 |

It also adds about 0.08 seconds to start-up.

**Shadows of the neon tubes**, against the version just before (same PC, average of two runs taken in turn, ms per frame):

| | Start | Corridor | Sign, head on | Junction | Close up | Along the wall |
|---|---|---|---|---|---|---|
| Before | 24.6 | 16.8 | 18.2 | 18.3 | 18.2 | 20.5 |
| With shadows | 24.8 | 17.1 | 18.7 | 18.7 | 19.0 | 20.9 |

They add 38 ms to start-up.

**Light that soaks into marble (F9)**, desktop PC, 22 Dec 2026: nothing a frame that can be measured (in front of David 23.6 ms on, 23.9 off; close to his ear 26.1 on, 27.4 off), 0.3 s at the start, 2.6 MB. MATERIALS.md entry 42.

**Rough reflections (F11)**, desktop PC, 23 Dec 2026: the satin ball in the sphere room adds 1.7 ms at the F1 stop (34.0 to 35.7) and 3.1 ms close to it (31.3 to 34.4). Sharp instead of rough: 1.5 and 2.1. Other rooms: nothing. MATERIALS.md entry 45.

**Bloom (F8)**, on the desktop PC (24 threads, no window, on and off turn about, 22 Dec 2026, ms per frame):

| | Start | Outdoors | Sphere room | Planetarium | Corridor | Cargo bay 2 | The zRay sign |
|---|---|---|---|---|---|---|---|
| Off | 27.9 | 23.2 | 33.2 | 11.1 | 31.6 | 27.3 | 21.4 |
| On, at first | 30.1 (+8%) | 25.4 (+9%) | 35.6 (+7%) | 13.9 (+25%) | 33.6 (+6%) | 29.7 (+9%) | 23.7 (+11%) |

It has since been made cheaper, timed the same way:

| | Start | Outdoors | Sphere room | Planetarium | Corridor | Cargo bay 2 | The zRay sign |
|---|---|---|---|---|---|---|---|
| Off | 27.6 | 23.1 | 33.2 | 11.1 | 31.2 | 27.2 | 21.1 |
| On | 28.3 (+3%) | 23.9 (+3%) | 33.9 (+2%) | 11.7 (+6%) | 31.8 (+2%) | 27.8 (+2%) | 21.9 (+4%) |

It costs about the same whatever's in view. See [MATERIALS.md](MATERIALS.md), entries 40 and 41.

**The first outdoor scene** (`outdoor.json`, since replaced by the hill; sun only, ms per frame):

| | Start, 16 threads | Mirror, 16 threads | Mostly sky, 16 threads | Start, 1 thread |
|---|---|---|---|---|
| Everything but haze | 23.5 | 32.1 | 12.8 | 226.4 |
| Haze (I) | +7.0 (+30%) | +13.7 (+43%) | +3.7 (+29%) | +62.8 (+28%) |

The settings panel (Tab) adds about 0.1 ms, whatever the view: 0.11 ms with the panel, 0.02 ms with only the top bar
(19 Dec 2026, time to hand the drawing to the graphics card).

| | Start, 1 light | Start, 10 lights | Mirror, 1 light | Mirror, 10 lights | Start, 1 light, 1 thread | Measured |
|---|---|---|---|---|---|---|
| Full picture, ms per frame | 29.1 | 80.0 | 29.6 | 90.2 | 239.1 | 19 Dec 2026, `7437886` |

**Reading it**

* 16 threads unless it says otherwise, 1280x720, everything on (soft shadows, highlights, bumps, 2 bounces).
* Best of 3 passes. At 16 threads, treat anything under about 2 ms as noise: the laptop's clock speed wanders.
* The rows don't add up to the whole frame, because features overlap. Reflected things need shadows too, for example.
* With 1 light the cache does nothing useful, because light 1 moves with you and can't be cached.
* "Mirror" is the camera facing the left mirror: `CAM=-200,0,0,-90,0`.

**Older entries**, each measured when it was added (start view, 16 threads, 1 light). See [MATERIALS.md](MATERIALS.md)
and [OPTIMIZATIONS.md](OPTIMIZATIONS.md):

| Change | Before | After |
|---|---|---|
| Two wall mirrors | 27.1 | 29.0 |
| Cheaper reflections (mirrored eye, cutoff, half detail) | 28.7 | 24.2 |
| Soft shadows | 23.9 | 29.1 |
| One program for any processor (lights 5 and 6) | 34.1 | 35.5 |
| Pixel order and no spinning between frames | no measurable change | |
| Start with every thread, not 6 (desktop PC, Ryzen 9 3900X, 24 threads, lights 5 and 6) | 75.5 | 22.4 |
| Reflections a tile at a time (desktop PC, 24 threads; by the glass ball 28.6 to 23.0) | 24.8 | 22.2 |
| A tree on the lawn (desktop PC, 24 threads, usual outdoor stop; looking up under it 10.3 to 21.2) | 23.5 | 24.5 |

To re-measure everything: close zray, then run `C:\Claude\zt\perf\feature-costs.sh <bench exe>` in Git Bash. It takes
about 15 minutes.
