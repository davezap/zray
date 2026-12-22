# Makes models/tree.glb, the tree on the lawn, out of nothing but sums: python tools/make_tree.py [leaves]   (needs numpy)
# The branches grow a step at a time towards points scattered through the crown, and each point goes once it's reached: that gives
# forks like a real tree's. Then each branch is as thick as what it carries needs, and the leaves go on the thin ones.
# In zRay's units (about 16 mm), y up here. The leaves are thin sheets: world.json's "through" lets light through those.
import json, math, os, struct, sys, zlib
import numpy as np
LEAVES = int(sys.argv[1]) if len(sys.argv) > 1 else 6000
NAME = sys.argv[2] if len(sys.argv) > 2 else 'tree.glb'
GLOSS = float(sys.argv[3]) if len(sys.argv) > 3 else 0.5          # the leaves' roughness
R = np.random.default_rng(7)
LOW, STEP = 165.0, 11.0       # the lowest leaves (you walk under them), and one step of growth

# The crown is a heap of rounded lumps, leaning a little, each with its own branches: middle, then half its width and height
LUMPS = [((-10, 345, 5), 92, 80), ((70, 300, 40), 88, 62), ((-85, 285, 45), 84, 60), ((25, 290, -85), 86, 62), ((-62, 262, -72), 78, 54), ((118, 240, -28), 62, 46), ((-125, 225, -8), 54, 40), ((35, 232, 108), 64, 44), ((-30, 395, -20), 58, 48)]
def crown(n):
    big = np.array([w * w * h for _, w, h in LUMPS]); out = []
    for k in R.choice(len(LUMPS), n, p=big / big.sum()):
        c, w, h = LUMPS[k]; d = R.normal(0, 1, 3); d *= R.uniform(0.35, 1) ** 0.5 / np.linalg.norm(d)
        out.append((c[0] + d[0] * w, max(c[1] + d[1] * h, LOW + 8), c[2] + d[2] * w))
    return np.array(out)

goals = crown(1500)
at, up = [np.array([0.0, -4.0, 0.0])], [-1]
while at[-1][1] < LOW - 20:     # the trunk, with a slight bend
    h = at[-1][1]; at.append(at[-1] + np.array([0.9 * math.sin(h / 38), STEP, 0.8 * math.cos(h / 47)])); up.append(len(at) - 2)
for _ in range(400):
    P = np.array(at); d = np.linalg.norm(goals[:, None] - P[None], axis=2); near, how = d.argmin(1), d.min(1)
    keep = how > 17; goals, near, how = goals[keep], near[keep], how[keep]
    if not len(goals): break
    pull = {}
    for g, n, h in zip(goals, near, how):
        if h < 130: pull.setdefault(int(n), []).append((g - at[n]) / h)
    grown = 0
    for n, v in pull.items():
        w = np.sum(v, 0); w /= np.linalg.norm(w) + 1e-9; w = w + np.array([0, 0.12, 0]) + R.normal(0, 0.10, 3); q = at[n] + STEP * w / np.linalg.norm(w)
        if min(np.linalg.norm(np.array(at[-300:]) - q, axis=1)) < 4: continue
        at.append(q); up.append(n); grown += 1
    if not grown: break
N = len(at); kids = [[] for _ in range(N)]
for k in range(1, N): kids[up[k]].append(k)
thick = np.zeros(N)
for k in range(N - 1, -1, -1): thick[k] = max(sum(thick[c] ** 2.35 for c in kids[k]) ** (1 / 2.35) * 1.004, 0.75)
thick *= 13.5 / thick[3]
thick = np.maximum(thick, 0.7)

pos, nor, tri = {0: [], 1: []}, {0: [], 1: []}, {0: [], 1: []}; uvs = []      # uvs: the bark's, in turns round and lengths along
BARK, LEAF = 0, 1
def limb(line, rad):            # a tapering tube along these points
    sides = 10 if rad[0] > 7 else 7 if rad[0] > 3 else 5 if rad[0] > 1.4 else 4
    line = np.array(line); side = None; base = len(pos[BARK]); far = 0; turns = max(round(rad[0] / 5), 1); sides += 1     # the last side is the first again, for the picture
    for k, p in enumerate(line):
        if k: far += np.linalg.norm(p - line[k - 1])
        d = line[min(k + 1, len(line) - 1)] - line[max(k - 1, 0)]; d /= np.linalg.norm(d)
        a = (side if side is not None else np.array([1.0, 0.13, 0.2])); a = a - d * a.dot(d); a /= np.linalg.norm(a); side = a; b = np.cross(d, a)
        for s in range(sides):
            t = 6.2831853 * (s % (sides - 1)) / (sides - 1); uvs.append((turns * s / (sides - 1), far / 60)); o = a * math.cos(t) + b * math.sin(t); r = rad[k]
            if p[1] < 26: r *= 1 + (0.62 + 0.2 * math.cos(3 * t + 1)) * ((26 - max(p[1], 0)) / 26) ** 2    # the roots flare out
            elif rad[k] > 5: r *= 1 + 0.05 * math.cos(4 * t + p[1] / 30)
            pos[BARK].append(p + o * r); nor[BARK].append(o)
        if k: 
            for s in range(sides - 1):
                i, j = base + (k - 1) * sides + s, base + (k - 1) * sides + s + 1
                tri[BARK] += [(i, j + sides, j), (i, i + sides, j + sides)]
ends = [0]
while ends:                     # each limb goes on along its thickest fork; the others start limbs of their own
    k = ends.pop(); line, rad = ([at[up[k]]], [min(thick[k] * 1.15, thick[up[k]])]) if k else ([], [])
    while True:
        line.append(at[k]); rad.append(thick[k])
        if not kids[k]: break
        c = sorted(kids[k], key=lambda q: -thick[q]); ends += c[1:]; k = c[0]
    line.append(line[-1] + (line[-1] - line[-2]) * 0.6); rad.append(0.25)
    limb(line, rad)

twigs = [k for k in range(1, N) if thick[k] < 1.9 and at[k][1] > LOW - 12]
weight = np.array([3.0 if not kids[k] else 1.0 for k in twigs]); weight /= weight.sum()
greens = 4; which = []
for n, t in enumerate(R.choice(len(twigs), LEAVES, p=weight)):
    k = twigs[t]; along = at[k] - at[up[k]]; along /= np.linalg.norm(along)
    root = at[k] - along * STEP * R.random(); out = root * [1, 0, 1]; out /= np.linalg.norm(out) + 1e-6
    tip = R.normal(0, 1, 3); tip = tip / np.linalg.norm(tip) + along * 0.7 + out * 0.5 + np.array([0, -0.35, 0]); tip /= np.linalg.norm(tip)
    face = np.array([0, 1.0, 0]) + R.normal(0, 0.42, 3) + out * 0.25; face -= tip * face.dot(tip); face /= np.linalg.norm(face); side = np.cross(tip, face)
    size = R.uniform(9.5, 14.5); stem = root + tip * R.uniform(1, 4) + R.normal(0, 1.2, 3); fold = 0.30
    q = lambda a, w, y=0: stem + tip * size * a + side * size * w + face * size * (abs(w) * fold + y)
    p = [q(0, 0), q(0.34, 0.29), q(0.70, 0.20, -0.03), q(1, 0, -0.10), q(0.70, -0.20, -0.03), q(0.34, -0.29)]
    b = len(pos[LEAF]); pos[LEAF] += p
    lean = [0, -1, -1, 0, 1, 1]; nor[LEAF] += [(face + side * fold * 0.9 * s) / np.linalg.norm(face + side * fold * 0.9 * s) for s in lean]
    tri[LEAF] += [(b, b + 3, b + 2), (b, b + 2, b + 1), (b, b + 5, b + 4), (b, b + 4, b + 3)]; which += [n % greens] * 4
# Triangles must go round the way their corners' normals say
for m in (BARK, LEAF):
    P, Q = np.array(pos[m]), np.array(nor[m]); T = np.array(tri[m]); c = np.cross(P[T[:, 1]] - P[T[:, 0]], P[T[:, 2]] - P[T[:, 0]])
    turn = (c * Q[T].sum(1)).sum(1) < 0; T[turn] = T[turn][:, [0, 2, 1]]; pos[m], nor[m], tri[m] = P, Q, T

# The bark's picture: ridges running up it, that split and join, with dark cracks between. It repeats both ways.
def png(px):
    chunk = lambda k, d: struct.pack('>I', len(d)) + k + d + struct.pack('>I', zlib.crc32(k + d))
    return b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', px.shape[1], px.shape[0], 8, 2, 0, 0, 0)) + chunk(b'IDAT', zlib.compress(b''.join(b'\0' + r.tobytes() for r in px), 9)) + chunk(b'IEND', b'')
S = 256; v, u = np.mgrid[0:S, 0:S] / S * 6.2831853
def waves(n, lo, hi, seed):        # smooth noise that repeats: many waves, `lo` across and `hi` along at most
    q = np.random.default_rng(seed); z = np.zeros((S, S))
    for _ in range(n): z += np.sin(q.integers(-lo, lo + 1) * u + q.integers(-hi, hi + 1) * v + q.uniform(0, 6.283))
    return z / math.sqrt(n / 2)
ridge = np.abs(np.sin(3.5 * u + 0.0 * v + 0.75 * waves(14, 3, 3, 1)) ) ** 0.6 * (0.75 + 0.25 * np.tanh(waves(20, 5, 9, 2))) + 0.10 * waves(40, 30, 14, 3)
ridge = np.clip(ridge, 0, 1)[..., None]
bark = np.array([46, 36, 29]) * (1 - ridge) + np.array([142, 122, 101]) * ridge + 5 * waves(12, 4, 3, 4)[..., None]
bark = png(np.clip(bark, 0, 255).astype('u1'))

data, views, accessors, prims = b'', [], [], []
def put(b, **more):
    global data
    data += b'\0' * (-len(data) % 4); views.append({"buffer": 0, "byteOffset": len(data), "byteLength": len(b)}); data += b; accessors.append({"bufferView": len(views) - 1, **more}); return len(accessors) - 1
which = np.array(which)
for m, mat in [(BARK, 0)] + [(LEAF, 1 + g) for g in range(greens)]:
    T = tri[m] if m == BARK else tri[m][which == mat - 1]; used, T = np.unique(T, return_inverse=True); P, Q = pos[m][used], nor[m][used]
    prims.append({"material": mat, "attributes": {"POSITION": put(P.astype('<f4').tobytes(), componentType=5126, type="VEC3", count=len(P), min=P.min(0).tolist(), max=P.max(0).tolist()),
        "NORMAL": put(Q.astype('<f4').tobytes(), componentType=5126, type="VEC3", count=len(Q)), "TEXCOORD_0": put((np.array(uvs)[used] if m == BARK else np.zeros((len(P), 2))).astype('<f4').tobytes(), componentType=5126, type="VEC2", count=len(P))}, "indices": put(T.reshape(-1).astype('<u4').tobytes(), componentType=5125, type="SCALAR", count=T.size)})
views.append({'buffer': 0, 'byteOffset': len(data), 'byteLength': len(bark)}); data += bark
def mat(name, c, rough, **more): return {"name": name, "doubleSided": name != "bark", "pbrMetallicRoughness": {"baseColorFactor": [*c, 1], "metallicFactor": 0, "roughnessFactor": rough, **more}}
top = {"asset": {"version": "2.0", "generator": "zRay make_tree.py"}, "scene": 0, "scenes": [{"nodes": [0]}], "nodes": [{"mesh": 0, "name": "tree"}], "meshes": [{"primitives": prims}],
    "materials": [mat("bark", [1, 1, 1], 1, baseColorTexture={"index": 0})] + [mat("leaf %d" % k, c, GLOSS) for k, c in enumerate([[0.055, 0.165, 0.022], [0.075, 0.19, 0.026], [0.048, 0.145, 0.026], [0.10, 0.205, 0.028]])], "textures": [{"source": 0}], "images": [{"bufferView": len(views) - 1, "mimeType": "image/png"}], "accessors": accessors, "bufferViews": views}
data += b'\0' * (-len(data) % 4); top["buffers"] = [{"byteLength": len(data)}]
text = json.dumps(top, separators=(',', ':')).encode(); text += b' ' * (-len(text) % 4)
out = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'models'); os.makedirs(out, exist_ok=True)
with open(os.path.join(out, NAME), 'wb') as f:
    f.write(struct.pack('<4sII', b'glTF', 2, 12 + 8 + len(text) + 8 + len(data)) + struct.pack('<I4s', len(text), b'JSON') + text + struct.pack('<I4s', len(data), b'BIN\0') + data)
a = np.concatenate([pos[0], pos[1]]); print('models/tree.glb: %d + %d triangles, %d leaves, %d pieces of branch' % (len(tri[0]), len(tri[1]), LEAVES, N), 'size', (a.max(0) - a.min(0)).round(), 'lowest leaf', pos[1][:, 1].min().round(), 'middle', ((a.max(0) + a.min(0)) / 2).round())
