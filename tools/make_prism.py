"""The exhibit about splitting light: a glass prism on a stand, a thin glowing slit to look at through it, and a magnifying lens
with a chart of fine lines behind it, and a brass rail in front. Each goes where you say. Run it again to move them: it takes
the old ones out first, and leaves every other line of the file alone.

    python tools/make_prism.py world.json out.json [--prism X Z TURN] [--slit X Z TURN] [--lens X Z TURN]
        [--rail X0 Z0 X1 Z1] [--dispersion D]

TURN is the way you look at it, in degrees from north, in steps of 90. The prism bends what you see to your left, so the slit
belongs on the wall behind it, about 111 to the left of a prism that's 100 in front of that wall. Stand 90 away from the prism, 70 from the lens.
Nearer than 65 to the prism or 60 to the lens it takes over 45 ms a frame, so the rail keeps you 83 away. It runs north and south at X0,
from Z0 to Z1, and back to the wall at X1. It's below the glass and the slit as you see them.
"""
import argparse, json, math
D = [-1740, -1560, 270], [-1839, -1671, 270], [-1740, -1350, 270]		# the third room of the West Hall
a = argparse.ArgumentParser(); a.add_argument('world'); a.add_argument('out')
for n, d in zip(('prism', 'slit', 'lens'), D): a.add_argument('--' + n, nargs=3, type=float, default=d)
a.add_argument('--rail', nargs=4, type=float, default=[-1682, -1730, -1840, -1285])
a.add_argument('--dispersion', type=float, default=0.05); a.add_argument('--no-places', action='store_true')
a = a.parse_args()
text = open(a.world, encoding='utf-8-sig', newline='').read(); nl = '\r\n' if '\r\n' in text else '\n'; lines = text.replace('\r\n', '\n').split('\n')
w = {'objects': []}; M = {}
M['prism glass'] = {"glass": 1.62, "dispersion": a.dispersion, "edge": 0.12}; M['lens glass'] = {"glass": 1.52, "dispersion": a.dispersion}
M['light slit'] = {"emit": 1.6}; M['chart line'] = {"emit": 0.9}; M['lens brass'] = {"specular": 0.7, "shininess": 60, "reflect": 0.12, "metal": True}
OLD = ('prism', 'light slit', 'lens', 'optics chart', 'optics rail')
MARBLE = [.5, .49, .47, 0]; BRASS = [.75, .55, .25, 0]
n = lambda v: round(v + 0.0, 4)

class Spot:		# x, z and a turn: `on` is away from you, `right` to your right
    def __init__(s, x, z, turn):
        t = math.radians(turn); s.x, s.z, s.turn = x, z, turn; s.sin, s.cos = round(math.sin(t)), round(math.cos(t))
        assert turn % 90 == 0
    def way(s, right, on): return right * s.cos + on * s.sin, on * s.cos - right * s.sin
    def at(s, right, y, on): x, z = s.way(right, on); return [n(s.x + x), n(y), n(s.z + z)]
    def box(s, d, right, y, on, wide, tall, deep):
        x, z = s.way(wide, deep); x, z = abs(x), abs(z); c = s.at(right, y, on)
        w['objects'].append({"type": 3, "desc": d, "material": "marble", "s": [n(c[0] - x / 2), n(y), n(c[2] - z / 2)], "e": [n(x), tall, n(z)], "colour": MARBLE, "texture": -1, "uvm": [1.0, 1.0]})
    def stand(s, d, top, wide, deep, on=0):
        s.box(d + ' stand foot', 0, 92, on, wide + 12, 8, deep + 12); s.box(d + ' stand', 0, top + 6, on, wide, 86 - top, deep); s.box(d + ' stand top', 0, top, on, wide + 8, 6, deep + 8)
    def sheet(s, d, right, y, on, wide, tall, material, colour):		# upright, facing you
        x, z = s.way(wide, 0)
        w['objects'].append({"type": 1, "desc": d, "material": material, "s": s.at(right, y, on), "da": [n(x), 0, n(z)], "db": [0, tall, 0], "colour": colour, "texture": -1, "uvm": [1.0, 1.0]})
    def rod(s, d, a, b, r): w['objects'].append({"type": 7, "desc": d, "material": "lens brass", "a": s.at(*a), "b": s.at(*b), "r": r, "round": True, "colour": BRASS, "shades": False})

p = Spot(*a.prism); p.stand('prism', 24, 48, 48)
w['objects'].append({"type": 8, "shape": "prism", "desc": "prism", "material": "prism glass", "s": p.at(0, -1, 0), "side": 36, "height": 50, "turn": p.turn + 66, "colour": [1, 1, 1, 0]})
s = Spot(*a.slit); s.sheet('light slit', -1.2, -45, 0, 2.4, 90, 'light slit', [1, 1, 1, 0])
l = Spot(*a.lens); l.stand('lens', 30, 48, 70, 20)
w['objects'].append({"type": 8, "shape": "lens", "desc": "lens", "material": "lens glass", "s": l.at(0, 0, 0), "r": 18, "curve": 60, "turn": l.turn, "colour": [1, 1, 1, 0]})
N, R = 28, 18.6
for k in range(N):
    q = [2 * math.pi * (k + i) / N for i in (0, 1)]
    l.rod('lens rim', *[(R * math.cos(t), R * math.sin(t), 0) for t in q], 1.3)
l.rod('lens stem', (0, 19, 0), (0, 30, 0), 1.6)
l.sheet('optics chart', -28, -26, 35, 56, 56, 'matte', [.02, .02, .025, 0])
for k in range(8):
    l.sheet('optics chart line', -25 + 7 * k, -24.6, 34.7, .8, 49.8, 'chart line', [1, 1, 1, 0]); l.sheet('optics chart line', -25, -24.6 + 7 * k, 34.7, 49.8, .8, 'chart line', [1, 1, 1, 0])
x0, z0, x1, z1 = a.rail; UP = 44
def tube(d, a, b, r, round_=True): w['objects'].append({"type": 7, "desc": 'optics rail' + d, "material": "brass", "a": a, "b": b, "r": r, "round": round_, "colour": [.62, .44, .16, 0]})
for q in ((x1, z0, x0, z0), (x0, z0, x0, z1), (x0, z1, x1, z1)): tube('', [q[0], UP, q[1]], [q[2], UP, q[3]], 3)
for k in range(4):
    z = n(z0 + (z1 - z0) * k / 3); tube(' post', [x0, UP, z], [x0, 96, z], 2.6, False); tube(' post foot', [x0, 96, z], [x0, 100, z], 11, False)

# Into the file: every object, material and place there is a line of its own
def named(line, key, names): return any(line.lstrip().startswith(('{"type"', '{ "name"', '{"name"')) and f'"{key}": "{x}' in line for x in names)
lines = [l for l in lines if not named(l, 'desc', OLD) and not any(l.lstrip().startswith(f'"{m}":') for m in M) and not (not a.no_places and named(l, 'name', ['splitting light"']))]
def add(where, new): k = next(i for i, l in enumerate(lines) if where in l); lines[k:k] = new
add('"desc": "plaque edge"', ['\t\t' + json.dumps(o) + ',' for o in w['objects']])
add('"glass":         {', [f'\t\t"{m}": {json.dumps(v)},' for m, v in M.items()])
if not a.no_places: add('"name": "the sphere room"', ['\t\t' + json.dumps({"name": "splitting light", "s": [p.at(0, 0, -90)[0], 0, p.at(0, 0, -90)[2]], "turn": n(p.turn - 12), "tilt": 0}) + ','])
text = '\n'.join(lines); json.loads(text)
open(a.out, 'w', encoding='utf8', newline='').write(text.replace('\n', nl))
