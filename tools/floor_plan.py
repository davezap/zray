"""Draws a floor plan of world.json, seen from above: python tools/floor_plan.py [world.json] [out.png]

North (+z) is up the page and +x is to the right. The neon sign faces north: you read it looking south.
Walls are dark lines, floors pale, balls circles, lamps yellow dots. The grid is every 500 units."""
import json, sys, math
from PIL import Image, ImageDraw, ImageFont

world = json.load(open(sys.argv[1] if len(sys.argv) > 1 else "world.json"))
out = sys.argv[2] if len(sys.argv) > 2 else "floor-plan.png"
X0, X1, Z0, Z1 = -3800, 2600, -5700, 1700		# the part of the world drawn
K, M = 0.18, 60									# pixels per unit, margin
W, H = int((X1 - X0) * K) + 2 * M + 40, int((Z1 - Z0) * K) + 2 * M
img = Image.new("RGB", (W, H), (250, 250, 246)); d = ImageDraw.Draw(img)
try: font = ImageFont.truetype("arial.ttf", 15); small = ImageFont.truetype("arial.ttf", 11); big = ImageFont.truetype("arialbd.ttf", 17)
except OSError: font = small = big = ImageFont.load_default()
P = lambda x, z: (M + (x - X0) * K, M + (Z1 - z) * K)		# +x right, +z (north) up

hill = world.get("hill", {})
if "lawn" in hill:
    a, b, c, e = hill["lawn"]; d.rectangle([*P(a, e), *P(b, c)], fill=(214, 236, 200))
if "over" in hill:
    a, b, c, e = hill["over"]; x = [*P(a, e), *P(b, c)]
    d.rectangle(x, fill=(236, 232, 218)); d.rectangle(x, outline=(150, 130, 90), width=2)
for g in range(-3500, 2601, 500):
    d.line([P(g, Z0), P(g, Z1)], fill=(225, 225, 225)); d.text((P(g, Z0)[0] - 14, M - 20), f"x {g}", fill=(150, 150, 150), font=small)
for g in range(-5500, 1701, 500):
    d.line([P(X0, g), P(X1, g)], fill=(225, 225, 225)); d.text((W - M - 36, P(0, g)[1] - 6), f"z {g}", fill=(150, 150, 150), font=small)

def corners(o):
    s, a, b = o["s"], o["da"], o["db"]
    return [s, [s[i] + a[i] for i in range(3)], [s[i] + a[i] + b[i] for i in range(3)], [s[i] + b[i] for i in range(3)]]
objs = world["objects"]
if "dome" in world:		# the planetarium's dome: a circle, as wide as it is round the middle
    D = world["dome"]; cx, cz, r = D["centre"][0], D["centre"][2], D["r"]
    d.ellipse([P(cx - r, cz + r), P(cx + r, cz - r)], fill=(30, 30, 45), outline=(20, 20, 20), width=3)
for o in objs:		# floors first
    if o["type"] == 1 and o["da"][1] == 0 and o["db"][1] == 0 and o["s"][1] >= 90:
        d.polygon([P(c[0], c[2]) for c in corners(o)], fill=(221, 214, 196) if "lawn" not in o.get("desc", "") else (200, 228, 185))
for o in objs:
    t, desc = o["type"], o.get("desc", "")
    if t == 1 and not (o["da"][1] == 0 and o["db"][1] == 0):
        cs = corners(o); xs = [c[0] for c in cs]; zs = [c[2] for c in cs]
        pts = sorted({(round(c[0], 1), round(c[2], 1)) for c in cs})
        a, b = pts[0], pts[-1]
        mat = o.get("material", "")
        col = (40, 120, 210) if mat == "mirror" else (230, 120, 0) if o.get("material") == "glow panel" else tuple(int(255 * min(1, max(0, v)) * 0.8) for v in o["colour"][:3]) if "Cornell" in desc and ("red" in desc or "green" in desc) else (40, 40, 40)
        d.line([P(*a), P(*b)], fill=col, width=4 if mat == "mirror" else 3)
    elif t == 2:
        x, z, r = o["s"][0], o["s"][2], o["r"]
        c = {"gold": (212, 170, 40), "copper": (200, 110, 70), "bronze": (170, 110, 50), "glass": (120, 190, 230)}.get(o.get("material"), (130, 130, 140))
        d.ellipse([P(x - r, z + r), P(x + r, z - r)], fill=c, outline=(60, 60, 60))
    elif t in (3, 4):
        s, e = o["s"], o["e"]
        d.rectangle([*P(s[0], s[2] + e[2]), *P(s[0] + e[0], s[2])], fill=(150, 200, 235) if t == 4 else (170, 170, 170), outline=(60, 60, 60))
for L in world["lights"]:
    if L.get("type") == 3 or "s" not in L: continue
    x, z = L["s"][0], L["s"][2]
    d.ellipse([P(x - 22, z + 22), P(x + 22, z - 22)], fill=(255, 215, 0), outline=(150, 110, 0))

def label(text, x, z, f=font, col=(20, 20, 20)):
    px, pz = P(x, z); w = d.textlength(text, font=f); d.text((px - w / 2, pz - 9), text, fill=col, font=f)
names = [("First room (start)", 0, 60), ("Hall", 0, -700), ("Neon sign hall", 150, -1100), ("Hall 3", 300, -2300),
         ("Cornell box", -340, -1650), ("Hall to the spheres", -760, -1990), ("Sphere room", -1060, -844), ("Planetarium", -2700, -1250),
         ("Tunnel", 500, -3150), ("Outside", 600, -3700), ("Water tank", 990, -4200)]
for n, x, z in names: label(n, x, z, big, (235, 235, 245) if n == "Planetarium" else (20, 20, 20))
label("neon sign", 0, -1240, small, (200, 0, 120))
d.line([P(150, -1203), P(-150, -1203)], fill=(255, 0, 160), width=5)
if "outside" in world:
    s = world["outside"]["s"]; label("outside view (F1)", s[0], s[2] + 70, small, (90, 90, 90))
    d.ellipse([P(s[0] - 15, s[2] + 15), P(s[0] + 15, s[2] - 15)], fill=(200, 40, 40))
label("Hill (everything inside it is indoors)", (hill["over"][0] + hill["over"][1]) / 2, hill["over"][2] + 80, font, (120, 100, 60)) if "over" in hill else None
d.text((M, H - M + 12), "North (+z) is up, +x is right. Grid 500 units. Lines: walls (blue = mirror). Dots: lamps.", fill=(80, 80, 80), font=font)
ax, az = W - 170, H - M - 70		# a north arrow, pointing +z
d.line([(ax, az + 40), (ax, az - 20)], fill=(0, 0, 0), width=3); d.polygon([(ax - 8, az - 10), (ax + 8, az - 10), (ax, az - 26)], fill=(0, 0, 0))
d.text((ax - 22, az - 46), "N (+z)", fill=(0, 0, 0), font=font); d.text((ax - 45, az + 20), "-x", fill=(0, 0, 0), font=font); d.text((ax + 22, az + 20), "+x", fill=(0, 0, 0), font=font)
img.save(out); print(out, W, H)
