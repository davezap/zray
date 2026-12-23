"""The exhibit about splitting light: a glass prism on a stand, a thin glowing slit to look at through it, and a magnifying lens
with a chart of fine lines behind it. Each goes where you say, so they can be moved to another room.

    python tools/make_prism.py world.json out.json [--prism X Z TURN] [--slit X Z TURN] [--lens X Z TURN] [--dispersion D]

TURN is the way you look at it, in degrees from north, in steps of 90. The prism bends what you see to your left, so the slit
belongs on the wall behind it, about 111 to the left of a prism that's 100 in front of that wall. Stand 90 away from the prism, 70 from the lens.
"""
import argparse, json, math
D = [-1000, -1640, 90], [-901, -1529, 90], [-1005, -1320, 90]		# in the gallery, for a try
a = argparse.ArgumentParser(); a.add_argument('world'); a.add_argument('out')
for n, d in zip(('prism', 'slit', 'lens'), D): a.add_argument('--' + n, nargs=3, type=float, default=d)
a.add_argument('--dispersion', type=float, default=0.05); a.add_argument('--no-places', action='store_true')
a = a.parse_args()
w = json.load(open(a.world, encoding='utf-8-sig')); M = w['materials']
M['prism glass'] = {"glass": 1.62, "dispersion": a.dispersion, "edge": 0.12}; M['lens glass'] = {"glass": 1.52, "dispersion": a.dispersion}
M['light slit'] = {"emit": 1.6}; M['chart line'] = {"emit": 0.9}; M['lens brass'] = {"specular": 0.7, "shininess": 60, "reflect": 0.12, "metal": True}
OLD = ('prism', 'light slit', 'lens', 'optics chart')
w['objects'] = [o for o in w['objects'] if not str(o.get('desc', '')).startswith(OLD)]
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
if not a.no_places:
    P = [q for q in w['places'] if q['name'] not in ('the prism', 'the lens')]
    P[1:1] = [{"name": "the prism", "s": p.at(0, 0, -90), "turn": n(p.turn - 12), "tilt": 0}, {"name": "the lens", "s": l.at(0, 0, -70), "turn": l.turn, "tilt": 0}]
    for q in P[1:3]: q['s'][1] = 0
    w['places'] = P
json.dump(w, open(a.out, 'w', encoding='utf8'), indent=1)
