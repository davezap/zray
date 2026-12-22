# Makes models/plant.glb, a potted plant for the shuttle dock, out of nothing but sums: python tools/make_plant.py
# It's also an example of the least a .glb needs. The pot's picture is drawn here too.
import json, math, os, struct, zlib

def png(w, h, px):
    def chunk(k, d): return struct.pack('>I', len(d)) + k + d + struct.pack('>I', zlib.crc32(k + d))
    rows = b''.join(b'\0' + bytes(px[y * w * 3:(y + 1) * w * 3]) for y in range(h))
    return b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', w, h, 8, 2, 0, 0, 0)) + chunk(b'IDAT', zlib.compress(rows, 9)) + chunk(b'IEND', b'')

def grid(f, nu, nv):    # a curved sheet: f(u, v) -> where; its way out is worked out from its neighbours
    pos, nor, uv, tri = [], [], [], []
    for j in range(nv + 1):
        for i in range(nu + 1):
            u, v, e = i / nu, j / nv, 1e-4
            p, a, b, c, d = f(u, v), f(u - e, v), f(u + e, v), f(u, v - e), f(u, v + e)
            x, y = [q - r for q, r in zip(b, a)], [q - r for q, r in zip(d, c)]
            n = [x[1] * y[2] - x[2] * y[1], x[2] * y[0] - x[0] * y[2], x[0] * y[1] - x[1] * y[0]]
            l = math.sqrt(sum(q * q for q in n)) or 1
            pos.append(p); nor.append([q / l for q in n]); uv.append([u, v])
    for j in range(nv):
        for i in range(nu):
            a = j * (nu + 1) + i; b = a + nu + 1
            tri += [a, a + 1, b + 1, a, b + 1, b]
    return pos, nor, uv, tri

def join(parts):
    P, N, U, T = [], [], [], []
    for p, n, u, t in parts: T += [k + len(P) for k in t]; P += p; N += n; U += u
    return P, N, U, T

# In metres, y up. The pot: a line turned round, from the inside of the rim, over it and down the outside.
LINE = [(0.150, 0.300), (0.156, 0.335), (0.166, 0.345), (0.180, 0.345), (0.188, 0.335), (0.186, 0.318), (0.176, 0.308), (0.178, 0.270), (0.180, 0.220), (0.172, 0.150), (0.152, 0.080), (0.130, 0.030), (0.122, 0.010), (0.112, 0.0), (0.0, 0.0)]
def along(line, t):     # a smooth curve through the points (Catmull-Rom)
    t = min(max(t, 0), 1) * (len(line) - 1); k = min(int(t), len(line) - 2); f = t - k
    q = [line[min(max(k + o, 0), len(line) - 1)] for o in (-1, 0, 1, 2)]
    return [0.5 * (2 * q[1][c] + (q[2][c] - q[0][c]) * f + (2 * q[0][c] - 5 * q[1][c] + 4 * q[2][c] - q[3][c]) * f * f + (3 * q[1][c] - q[0][c] - 3 * q[2][c] + q[3][c]) * f ** 3) for c in (0, 1)]
def pot(u, v):
    r, y = along(LINE, v); a = 2 * math.pi * u
    return [r * math.cos(a), y, r * math.sin(a)]
def soil(u, v): a = 2 * math.pi * u; r = 0.153 * v; return [r * math.cos(a), 0.312 + 0.006 * math.sin(7 * a) * v * (1 - v) * 4, r * math.sin(a)]

def leaf(k):            # a blade that rises, arches over and tapers, folded a little along its middle
    turn, tall, reach = 2.399963 * k, 0.62 - 0.016 * k, 0.10 + 0.024 * k
    def f(u, v):
        v = max(v, 0)
        out, up = 0.02 + 0.05 * (k / 20) + reach * v ** 1.6, 0.31 + tall * (v * 1.35 - 0.62 * v ** 2.6)
        wide = 0.036 * (max(math.sin(math.pi * min(max(0.12 + 0.88 * v, 0), 1)), 0) ** 0.6) + 0.001
        s = (u * 2 - 1) * wide; up += abs(s) * 0.45; sway = 0.03 * math.sin(2.5 * v + k)
        c, d = math.cos(turn), math.sin(turn)
        return [out * c - (s + sway * v) * d, up, out * d + (s + sway * v) * c]
    return f

W, H = 512, 512
px = bytearray()
for y in range(H):
    for x in range(W):
        v, u = y / H * 14, x / W * 12
        c = (205, 98, 62)                               # terracotta
        if 7.0 < v < 9.6:                               # a cream band, blue zigzags in it
            c = (238, 226, 200)
            z = abs((u % 1) - 0.5) * 2
            if abs(v - 7.5 - z * 1.5) < 0.22: c = (38, 84, 140)
        if abs(v - 7.0) < 0.10 or abs(v - 9.6) < 0.12: c = (60, 40, 34)
        g = ((x * 7919 + y * 104729) ^ (x * y * 31)) % 9 - 4
        px += bytes(min(max(q + g, 0), 255) for q in c)
meshes = [(grid(pot, 72, 70), 0), (grid(soil, 32, 4), 1), (join([grid(leaf(k), 6, 26) for k in range(10)]), 2), (join([grid(leaf(k), 6, 26) for k in range(10, 20)]), 3)]

data, views, accessors, prims = b'', [], [], []
def put(b, **more):
    global data
    data += b'\0' * (-len(data) % 4); views.append({"buffer": 0, "byteOffset": len(data), "byteLength": len(b)}); data += b
    if more: accessors.append({"bufferView": len(views) - 1, **more})
    return len(accessors) - 1 if more else len(views) - 1
for (p, n, u, t), m in meshes:
    f = lambda rows: b''.join(struct.pack('<%df' % len(r), *r) for r in rows)
    prims.append({"material": m, "attributes": {
        "POSITION": put(f(p), componentType=5126, type="VEC3", count=len(p), min=[min(q[c] for q in p) for c in range(3)], max=[max(q[c] for q in p) for c in range(3)]),
        "NORMAL": put(f(n), componentType=5126, type="VEC3", count=len(n)), "TEXCOORD_0": put(f(u), componentType=5126, type="VEC2", count=len(u))},
        "indices": put(struct.pack('<%dI' % len(t), *t), componentType=5125, type="SCALAR", count=len(t))})
image = put(png(W, H, px))
def mat(name, colour, rough, **more): return {"name": name, "doubleSided": True, "pbrMetallicRoughness": {"baseColorFactor": [*colour, 1], "metallicFactor": 0, "roughnessFactor": rough, **more}}
top = {"asset": {"version": "2.0", "generator": "zRay make_plant.py"}, "scene": 0, "scenes": [{"nodes": [0]}], "nodes": [{"mesh": 0, "name": "plant"}], "meshes": [{"primitives": prims}],
    "materials": [mat("pot", [1, 1, 1], 0.25, baseColorTexture={"index": 0}), mat("soil", [0.03, 0.018, 0.01], 1), mat("leaf", [0.045, 0.20, 0.03], 0.45), mat("new leaf", [0.10, 0.30, 0.04], 0.45)],
    "textures": [{"source": 0}], "images": [{"bufferView": image, "mimeType": "image/png"}], "accessors": accessors, "bufferViews": views}
data += b'\0' * (-len(data) % 4); top["buffers"] = [{"byteLength": len(data)}]
text = json.dumps(top, separators=(',', ':')).encode(); text += b' ' * (-len(text) % 4)
out = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'models'); os.makedirs(out, exist_ok=True)
with open(os.path.join(out, 'plant.glb'), 'wb') as f:
    f.write(struct.pack('<4sII', b'glTF', 2, 12 + 8 + len(text) + 8 + len(data)) + struct.pack('<I4s', len(text), b'JSON') + text + struct.pack('<I4s', len(data), b'BIN\0') + data)
print('models/plant.glb:', sum(len(t) // 3 for (_, _, _, t), _ in meshes), 'triangles')
