#pragma once
#include <array>
// The ground outside: a hill with the rooms inside it, a tunnel mouth, and land out to the horizon.
// Included by engine.cpp, after the SIMD helpers.
//
// It's a grid of heights made into triangles, about 100,000 of them, so rays can't just test them all.
// They go in a tree of boxes (a BVH): each box holds up to 8 smaller ones, down to groups of 8 triangles. A ray that
// misses a box skips everything in it, so it only looks at a few dozen boxes and a few groups.

#ifdef ZRAY_SIMD
const int TRI_LANES = ZRAY_SIMD;
#else
const int TRI_LANES = 8;
#endif

struct Tri { Vec3 a, b, c; };
struct TriBlock { float px[TRI_LANES], py[TRI_LANES], pz[TRI_LANES], ax[TRI_LANES], ay[TRI_LANES], az[TRI_LANES], bx[TRI_LANES], by[TRI_LANES], bz[TRI_LANES]; };	// a corner, and the two edges from it
struct TreeNode { float lo[2][3], hi[2][3]; int kid[2]; int spare[2]; };	// kid: a node, or if negative, ~(a block of triangles)
struct WideNode { float x0[TRI_LANES], x1[TRI_LANES], y0[TRI_LANES], y1[TRI_LANES], z0[TRI_LANES], z1[TRI_LANES]; int kid[TRI_LANES]; };	// up to 8 boxes, to test all at once
const float TRI_EDGE = 1e-4f;	// triangles overlap by this much, so no ray slips between two

// Nearest of a block's triangles between tmin and R, or R if none. Both sides count. (Moller and Trumbore's test.)
static inline float block_nearest(const TriBlock& B, const Vec3& o, const Vec3& r, float tmin, float R)
{
	for (int k = 0; k < TRI_LANES; k++) {
		const float hx = r.y * B.bz[k] - r.z * B.by[k], hy = r.z * B.bx[k] - r.x * B.bz[k], hz = r.x * B.by[k] - r.y * B.bx[k];
		const float det = (B.ax[k] * hx + B.ay[k] * hy) + B.az[k] * hz;
		if (det == 0) continue;
		const float inv = 1.0f / det, sx = o.x - B.px[k], sy = o.y - B.py[k], sz = o.z - B.pz[k];
		const float u = ((sx * hx + sy * hy) + sz * hz) * inv;
		if (!(u >= -TRI_EDGE)) continue;
		const float qx = sy * B.az[k] - sz * B.ay[k], qy = sz * B.ax[k] - sx * B.az[k], qz = sx * B.ay[k] - sy * B.ax[k];
		const float v = ((r.x * qx + r.y * qy) + r.z * qz) * inv;
		if (!(v >= -TRI_EDGE) || !(u + v <= 1 + TRI_EDGE)) continue;
		const float t = ((B.bx[k] * qx + B.by[k] * qy) + B.bz[k] * qz) * inv;
		if (t > tmin && t < R) R = t;
	}
	return R;
}

#ifdef ZRAY_SIMD
ZRAY_FN static inline float block_nearest_simd(const TriBlock& B, const Vec3& o, const Vec3& r, float tmin, float R)
{
	const vf rx = vset(r.x), ry = vset(r.y), rz = vset(r.z), ax = vld(B.ax), ay = vld(B.ay), az = vld(B.az), bx = vld(B.bx), by = vld(B.by), bz = vld(B.bz);
	const vf hx = vsub(vmul(ry, bz), vmul(rz, by)), hy = vsub(vmul(rz, bx), vmul(rx, bz)), hz = vsub(vmul(rx, by), vmul(ry, bx));
	const vf inv = vdiv(vset(1.0f), vadd(vadd(vmul(ax, hx), vmul(ay, hy)), vmul(az, hz)));	// 1/0 fails every test below
	const vf sx = vsub(vset(o.x), vld(B.px)), sy = vsub(vset(o.y), vld(B.py)), sz = vsub(vset(o.z), vld(B.pz));
	const vf u = vmul(vadd(vadd(vmul(sx, hx), vmul(sy, hy)), vmul(sz, hz)), inv);
	const vf qx = vsub(vmul(sy, az), vmul(sz, ay)), qy = vsub(vmul(sz, ax), vmul(sx, az)), qz = vsub(vmul(sx, ay), vmul(sy, ax));
	const vf v = vmul(vadd(vadd(vmul(rx, qx), vmul(ry, qy)), vmul(rz, qz)), inv);
	vm m = vand(vand(vge(u, vset(-TRI_EDGE)), vge(v, vset(-TRI_EDGE))), vle(vadd(u, v), vset(1 + TRI_EDGE)));
	if (!vbits(m)) return R;
	const vf t = vmul(vadd(vadd(vmul(bx, qx), vmul(by, qy)), vmul(bz, qz)), inv);
	m = vand(m, vand(vgt(t, vset(tmin)), vlt(t, vset(R))));
	unsigned bits = vbits(m);
	if (!bits) return R;
	alignas(64) float T[ZRAY_SIMD]; vst(T, t);
	for (; bits; bits &= bits - 1) R = std::min(R, T[std::countr_zero(bits)]);
	return R;
}
#endif

struct TriangleTree
{
	std::vector<TreeNode> nodes; std::vector<TriBlock> blocks;
	std::vector<WideNode> wide;
	std::vector<int> ids;		// which triangle is in each lane of each block; -1 = none

	void build(const std::vector<Tri>& tris)
	{
		nodes.clear(); blocks.clear(); ids.clear();
		struct Box {
			float lo[3] = { 1e30f, 1e30f, 1e30f }, hi[3] = { -1e30f, -1e30f, -1e30f };
			void add(const float* a, const float* b) { for (int k = 0; k < 3; k++) { lo[k] = std::min(lo[k], a[k]); hi[k] = std::max(hi[k], b[k]); } }
			float area() const { const float x = hi[0] - lo[0], y = hi[1] - lo[1], z = hi[2] - lo[2]; return x < 0 ? 0 : x * y + y * z + z * x; }
		};
		struct Item { Box box; float mid[3]; int tri; };
		std::vector<Item> items(tris.size());
		for (size_t k = 0; k < tris.size(); k++) {
			for (const Vec3& p : { tris[k].a, tris[k].b, tris[k].c }) { const float q[3] = { p.x, p.y, p.z }; items[k].box.add(q, q); }
			for (int c = 0; c < 3; c++) items[k].mid[c] = (items[k].box.lo[c] + items[k].box.hi[c]) * 0.5f;
			items[k].tri = static_cast<int>(k);
		}
		// Split where it makes the two boxes' areas, times what's in them, smallest: a ray's chance of hitting a
		// box goes by its area.
		auto split = [&](auto& self, int from, int to) -> std::pair<int, Box> {
			Box all, mids;
			for (int k = from; k < to; k++) { all.add(items[k].box.lo, items[k].box.hi); mids.add(items[k].mid, items[k].mid); }
			if (to - from <= TRI_LANES) {
				TriBlock B = {};		// empty lanes have no size, so nothing hits them
				for (int k = from; k < to; k++) {
					const Tri& t = tris[items[k].tri]; const Vec3 e = t.b - t.a, f = t.c - t.a; const int l = k - from;
					B.px[l] = t.a.x; B.py[l] = t.a.y; B.pz[l] = t.a.z; B.ax[l] = e.x; B.ay[l] = e.y; B.az[l] = e.z; B.bx[l] = f.x; B.by[l] = f.y; B.bz[l] = f.z;
				}
				blocks.push_back(B);
				for (int l = 0; l < TRI_LANES; l++) ids.push_back(from + l < to ? items[from + l].tri : -1);
				return { ~static_cast<int>(blocks.size() - 1), all };
			}
			const int BINS = 16;
			float best = 1e30f, cut = 0; int axis = -1;
			for (int c = 0; c < 3; c++) {
				const float size = mids.hi[c] - mids.lo[c];
				if (size <= 0) continue;
				Box bin[BINS]; int count[BINS] = {};
				for (int k = from; k < to; k++) { const int b = std::min(static_cast<int>((items[k].mid[c] - mids.lo[c]) / size * BINS), BINS - 1); bin[b].add(items[k].box.lo, items[k].box.hi); count[b]++; }
				float right[BINS]; Box R; int n = 0;
				for (int b = BINS - 1; b > 0; b--) { R.add(bin[b].lo, bin[b].hi); n += count[b]; right[b] = R.area() * ((n + TRI_LANES - 1) / TRI_LANES); }
				Box L; n = 0;
				for (int b = 0; b < BINS - 1; b++) {
					L.add(bin[b].lo, bin[b].hi); n += count[b];
					if (n == 0 || n == to - from) continue;
					const float cost = L.area() * ((n + TRI_LANES - 1) / TRI_LANES) + right[b + 1];
					if (cost < best) { best = cost; axis = c; cut = static_cast<float>(b + 1); }
				}
			}
			int mid = (from + to) / 2;
			if (axis >= 0) {
				const float lo = mids.lo[axis], size = mids.hi[axis] - lo;
				mid = static_cast<int>(std::partition(items.begin() + from, items.begin() + to, [&](const Item& i) { return std::min(static_cast<int>((i.mid[axis] - lo) / size * BINS), BINS - 1) < cut; }) - items.begin());
			}
			const int me = static_cast<int>(nodes.size());
			nodes.emplace_back();
			const std::pair<int, Box> kid[2] = { self(self, from, mid), self(self, mid, to) };
			for (int s = 0; s < 2; s++) { nodes[me].kid[s] = kid[s].first; for (int c = 0; c < 3; c++) { nodes[me].lo[s][c] = kid[s].second.lo[c]; nodes[me].hi[s][c] = kid[s].second.hi[c]; } }
			return { me, all };
		};
		wide.clear();
		if (static_cast<int>(tris.size()) > TRI_LANES) { split(split, 0, static_cast<int>(tris.size())); widen(0); }
	}

	// Two boxes to a node is easy to build. One instruction can test 8, so join each node with the ones under it,
	// opening the biggest box each time, until it has 8.
	int widen(int top)
	{
		struct Slot { int kid; const float* lo, * hi; };
		std::vector<Slot> s;
		auto open = [&](int n) { for (int k = 0; k < 2; k++) s.push_back({ nodes[n].kid[k], nodes[n].lo[k], nodes[n].hi[k] }); };
		open(top);
		while (static_cast<int>(s.size()) < TRI_LANES) {
			int pick = -1; float best = -1;
			for (int k = 0; k < static_cast<int>(s.size()); k++) {
				if (s[k].kid < 0) continue;
				const float x = s[k].hi[0] - s[k].lo[0], y = s[k].hi[1] - s[k].lo[1], z = s[k].hi[2] - s[k].lo[2], a = x * y + y * z + z * x;
				if (a > best) { best = a; pick = k; }
			}
			if (pick < 0) break;
			const int n = s[pick].kid; s.erase(s.begin() + pick); open(n);
		}
		const int me = static_cast<int>(wide.size());
		wide.emplace_back();
		for (int k = 0; k < TRI_LANES; k++) {
			WideNode& N = wide[me];
			const bool used = k < static_cast<int>(s.size());		// an empty slot is a box nothing can be in
			N.x0[k] = used ? s[k].lo[0] : 1e30f; N.y0[k] = used ? s[k].lo[1] : 1e30f; N.z0[k] = used ? s[k].lo[2] : 1e30f;
			N.x1[k] = used ? s[k].hi[0] : 1e30f; N.y1[k] = used ? s[k].hi[1] : 1e30f; N.z1[k] = used ? s[k].hi[2] : 1e30f;
			N.kid[k] = 0;
		}
		for (int k = 0; k < static_cast<int>(s.size()); k++) { const int kid = s[k].kid < 0 ? s[k].kid : widen(s[k].kid); wide[me].kid[k] = kid; }
		return me;
	}

	// Which of a node's boxes the ray goes through before R, and where it goes in.
	static unsigned boxes(const WideNode& N, const Vec3& o, const Vec3& inv, float R, float* in)
	{
		unsigned bits = 0;
		for (int k = 0; k < TRI_LANES; k++) {
			const float x0 = (N.x0[k] - o.x) * inv.x, x1 = (N.x1[k] - o.x) * inv.x, y0 = (N.y0[k] - o.y) * inv.y, y1 = (N.y1[k] - o.y) * inv.y, z0 = (N.z0[k] - o.z) * inv.z, z1 = (N.z1[k] - o.z) * inv.z;
			in[k] = std::max(std::max(std::min(x0, x1), std::min(y0, y1)), std::max(std::min(z0, z1), 0.0f));
			const float out = std::min(std::min(std::max(x0, x1), std::max(y0, y1)), std::min(std::max(z0, z1), R));
			if (in[k] <= out * 1.00001f) bits |= 1u << k;		// a little over, as flat boxes have no thickness
		}
		return bits;
	}
#ifdef ZRAY_SIMD
	ZRAY_FN static inline unsigned boxes_simd(const WideNode& N, const Vec3& o, const Vec3& inv, float R, float* in)
	{
		const vf ox = vset(o.x), oy = vset(o.y), oz = vset(o.z), ix = vset(inv.x), iy = vset(inv.y), iz = vset(inv.z);
		const vf x0 = vmul(vsub(vld(N.x0), ox), ix), x1 = vmul(vsub(vld(N.x1), ox), ix), y0 = vmul(vsub(vld(N.y0), oy), iy), y1 = vmul(vsub(vld(N.y1), oy), iy), z0 = vmul(vsub(vld(N.z0), oz), iz), z1 = vmul(vsub(vld(N.z1), oz), iz);
		const vf from = vmax(vmax(vmin(x0, x1), vmin(y0, y1)), vmax(vmin(z0, z1), vset(0.0f)));
		const vf to = vmin(vmin(vmax(x0, x1), vmax(y0, y1)), vmin(vmax(z0, z1), vset(R)));
		vst(in, from);
		return vbits(vle(from, vmul(to, vset(1.00001f))));
	}
#endif

	// Distance to the nearest triangle between tmin and R, or R if there's none. ANY: any of them will do.
	// WHICH: also which block it's in (which() tells you the triangle).
	template<bool ANY, bool WHICH = false> float walk(const Vec3& o, const Vec3& r, float tmin, float R, int* block = nullptr) const
	{
		if (wide.empty()) return R;
		auto flip = [](float x) { return 1 / (std::fabs(x) < 1e-20f ? 1e-20f : x); };
		const Vec3 inv = { flip(r.x), flip(r.y), flip(r.z) };
		struct Wait { int node; float in; } stack[256]; int depth = 0, at = 0;
		for (;;) {
			if (at < 0) {
#ifdef ZRAY_SIMD
				const float t = g_use_simd ? block_nearest_simd(blocks[~at], o, r, tmin, R) : block_nearest(blocks[~at], o, r, tmin, R);
#else
				const float t = block_nearest(blocks[~at], o, r, tmin, R);
#endif
				if (ANY && t < R) return t;
				if constexpr (WHICH) if (t < R) *block = ~at;
				R = t;
			}
			else {
				const WideNode& N = wide[at];
				alignas(64) float in[TRI_LANES];
#ifdef ZRAY_SIMD
				unsigned bits = g_use_simd ? boxes_simd(N, o, inv, R, in) : boxes(N, o, inv, R, in);
#else
				unsigned bits = boxes(N, o, inv, R, in);
#endif
				// Nearest first: keep the rest in order, furthest at the bottom.
				const int base = depth;
				for (; bits; bits &= bits - 1) {
					const int k = std::countr_zero(bits);
					int j = depth++;
					for (; !ANY && j > base && stack[j - 1].in < in[k]; j--) stack[j] = stack[j - 1];
					stack[j] = { N.kid[k], in[k] };
				}
			}
			do { if (!depth) return R; depth--; } while (stack[depth].in >= R);
			at = stack[depth].node;
		}
	}

	// The triangle in this block that the ray meets nearest to t along it.
	int which(int block, const Vec3& o, const Vec3& r, float t) const
	{
		const TriBlock& B = blocks[block]; int best = -1; float off = 1e30f;
		for (int k = 0; k < TRI_LANES; k++) {
			const int id = ids[static_cast<size_t>(block) * TRI_LANES + k];
			if (id < 0) continue;
			TriBlock one = {};
			one.px[0] = B.px[k]; one.py[0] = B.py[k]; one.pz[0] = B.pz[k]; one.ax[0] = B.ax[k]; one.ay[0] = B.ay[k]; one.az[0] = B.az[k]; one.bx[0] = B.bx[k]; one.by[0] = B.by[k]; one.bz[0] = B.bz[k];
			const float s = block_nearest(one, o, r, 0, 1e30f);
			if (std::fabs(s - t) < off || best < 0) { off = std::fabs(s - t); best = id; }
		}
		return best;
	}
};

// y points down, so "higher" is a smaller y.
struct Ground
{
	bool on = false;
	TriangleTree tree;
	ZRay_Object* object = nullptr;
	float level = 100;									// y of the flat land
	float mouth_x0 = 0, mouth_x1 = 0, mouth_y0 = 0, mouth_y1 = 0, mouth_z = 0;		// the tunnel's opening; it faces -z
	float rooms[4] = {}, height = 0, slope_x = 1, slope_front = 1, slope_back = 1;	// what the hill covers: x0, x1, z0, z1
	float cell = 40, core[4] = {}, meadow[4] = {}, far_ = 40000;
	std::vector<float> xs, zs; std::vector<int> x_at, z_at;	// where the grid lines are, and which one starts each 40-unit strip
	struct Corner { float y; Vec3 up; float tint; float sun = 1; };	// sun: how much of it gets past the hills to here
	std::vector<Corner> corners;
	int triangles = 0;

	static float ramp(float x) { x = std::min(std::max(x, 0.0f), 1.0f); return x * x * (3 - 2 * x); }
	// Smooth random hills, 0..1, about `size` across.
	static float lumps(float x, float z, float size, unsigned seed)
	{
		x /= size; z /= size;
		const float fx = std::floor(x), fz = std::floor(z);
		auto corner = [&](int i, int j) { unsigned h = (static_cast<unsigned>(static_cast<int>(fx) + i) * 374761393u + static_cast<unsigned>(static_cast<int>(fz) + j) * 668265263u) ^ (seed * 2246822519u); h = (h ^ (h >> 13)) * 1274126177u; return static_cast<float>((h ^ (h >> 16)) & 0xffff) / 65535.0f; };
		const float u = ramp(x - fx), v = ramp(z - fz);
		return (corner(0, 0) * (1 - u) + corner(1, 0) * u) * (1 - v) + (corner(0, 1) * (1 - u) + corner(1, 1) * u) * v;
	}

	// How far the land rises above the flat at x, z. `cut`: in front of the tunnel mouth the hill has been cut away.
	float rise(float x, float z, bool cut) const
	{
		auto past = [](float v, float lo, float hi) { return std::max(std::max(lo - v, v - hi), 0.0f); };
		const float dx = past(x, rooms[0], rooms[1]) / slope_x, dz = z < rooms[2] ? (rooms[2] - z) / slope_front : std::max(z - rooms[3], 0.0f) / slope_back;
		const float big = ramp(1 - std::sqrt(dx * dx + dz * dz));
		const float nx = past(x, mouth_x0 - 30, mouth_x1 + 30) / 270, nz = past(z, mouth_z, rooms[2]) / 270;
		const float nose = cut ? 0 : 0.84f * ramp(1 - std::sqrt(nx * nx + nz * nz));
		const float lumpy = 1 + 0.45f * lumps(x, z, 520, 1) * ramp((z - mouth_z - 250) / 700);
		// Rolling land further out, and bigger hills on the horizon.
		const float ax = past(x, -900, 1900), az = past(z, mouth_z - 2300, mouth_z + 400), away = std::sqrt(ax * ax + az * az);
		const float land = ramp(away / 2600) * 130 * lumps(x, z, 1300, 2) + ramp((away - 2500) / 14000) * 2600 * lumps(x, z, 7000, 3) * lumps(x, z, 11000, 4);
		return height * (1 - (1 - big) * (1 - nose)) * lumpy + land;
	}

	void build()
	{
		// Grid lines are `cell` apart near the hill and spread out further away.
		auto lines = [&](float lo, float hi, std::vector<float>& out) {
			std::vector<float> left;
			float step = cell;
			for (float v = lo; v > -far_;) { step *= 1.1f; v -= step; left.push_back(v); }
			out.assign(left.rbegin(), left.rend());
			for (float v = lo; v < hi + 1; v += cell) out.push_back(v);
			step = cell;
			for (float v = out.back(); v < far_;) { step *= 1.1f; v += step; out.push_back(v); }
		};
		lines(core[0], core[1], xs); lines(core[2], core[3], zs);
		zs.insert(std::upper_bound(zs.begin(), zs.end(), mouth_z), mouth_z + 1);		// the hill ends in a cliff here, with the stone front over it
		auto index = [&](const std::vector<float>& v, std::vector<int>& at) {
			at.clear(); int i = 0;
			for (float p = v.front(); p < v.back() + cell; p += cell) { while (i + 2 < static_cast<int>(v.size()) && v[i + 1] <= p) i++; at.push_back(i); }
		};
		index(xs, x_at); index(zs, z_at);

		const int W = static_cast<int>(xs.size()), H = static_cast<int>(zs.size());
		corners.resize(static_cast<size_t>(W) * H);
		for (int j = 0; j < H; j++) for (int i = 0; i < W; i++) {
			const float x = xs[i], z = zs[j]; const bool cut = z <= mouth_z;
			Corner& c = corners[static_cast<size_t>(j) * W + i];
			c.y = level - rise(x, z, cut);
			const float e = std::max(10.0f, 0.3f * (i ? x - xs[i - 1] : 0));
			const float sx = (rise(x + e, z, cut) - rise(x - e, z, cut)) / (2 * e), sz = (rise(x, z + e, cut) - rise(x, cut ? z - e : std::max(z - e, mouth_z + 1), cut)) / (cut ? 2 * e : z + e - std::max(z - e, mouth_z + 1));
			c.up = Vec3{ -sx, -1, -sz }.unitary();
			const bool flat = x >= meadow[0] && x <= meadow[1] && z >= meadow[2] && z <= meadow[3];
			c.tint = flat ? 1 : 1 + 0.35f * (lumps(x, z, 400, 5) - 0.6f) * ramp((level - c.y) / 150);
		}
		std::vector<Tri> tris;
		auto at = [&](int i, int j) { return Vec3{ xs[i], corners[static_cast<size_t>(j) * W + i].y, zs[j] }; };
		for (int j = 0; j + 1 < H; j++) for (int i = 0; i + 1 < W; i++) {
			if (zs[j] == mouth_z && xs[i] >= mouth_x0 && xs[i + 1] <= mouth_x1) continue;		// the way in
			if (xs[i] >= meadow[0] + cell && xs[i + 1] <= meadow[1] - cell && zs[j] >= meadow[2] + cell && zs[j + 1] <= meadow[3] - cell) continue;	// the lawn is one flat panel, which is quicker
			tris.push_back({ at(i, j), at(i + 1, j), at(i, j + 1) }); tris.push_back({ at(i + 1, j + 1), at(i, j + 1), at(i + 1, j) });
		}
		triangles = static_cast<int>(tris.size());
		tree.build(tris);
	}

	static int strip(const std::vector<float>& v, const std::vector<int>& at, float cell, float p)
	{
		const int s = std::min(std::max(static_cast<int>((p - v.front()) / cell), 0), static_cast<int>(at.size()) - 1);
		int i = at[s];
		while (i + 2 < static_cast<int>(v.size()) && v[i + 1] <= p) i++;
		return i;
	}
	// Blend the four grid corners round x, z.
	struct Spot { const Corner* a, * b; float fx, fz; };
	Spot spot(float x, float z) const
	{
		const int i = strip(xs, x_at, cell, x), j = strip(zs, z_at, cell, z);
		const Corner* a = &corners[static_cast<size_t>(j) * xs.size() + i];
		return { a, a + xs.size(), std::min(std::max((x - xs[i]) / (xs[i + 1] - xs[i]), 0.0f), 1.0f), std::min(std::max((z - zs[j]) / (zs[j + 1] - zs[j]), 0.0f), 1.0f) };
	}
	float y_at(float x, float z) const { const Spot s = spot(x, z); return (s.a[0].y * (1 - s.fx) + s.a[1].y * s.fx) * (1 - s.fz) + (s.b[0].y * (1 - s.fx) + s.b[1].y * s.fx) * s.fz; }
	// The hills' own shadows, worked out at the grid corners and blended between them. Done when the sun moves.
	void shade_hills(const Vec3& to_sun, float sun_angle)
	{
		Vec3 sun = to_sun, side = Vec3{ -to_sun.z, 0, to_sun.x }.unitary(), top = side.cross_product(sun);
		std::atomic<int> next(0);
		const int W = static_cast<int>(xs.size()), H = static_cast<int>(zs.size());
		auto work = [&]() {
			for (int j; (j = next.fetch_add(1)) < H;) for (int i = 0; i < W; i++) {
				Corner& c = corners[static_cast<size_t>(j) * W + i];
				const Vec3 p = Vec3{ xs[i], c.y, zs[j] } + c.up * 4.0f;
				int open = 0;
				for (int k = 0; k < 4; k++) {	// four spots on the sun's disc
					const float a = k * 1.5707963f + 0.6f;
					open += tree.walk<true>(p, (to_sun + side * (std::cos(a) * sun_angle * 0.7f) + top * (std::sin(a) * sun_angle * 0.7f)).unitary(), 0.01f, 1e30f) == 1e30f;
				}
				c.sun = open * 0.25f;
			}
		};
		std::vector<std::thread> pool;
		for (unsigned k = 1; k < std::min(16u, std::thread::hardware_concurrency()); k++) pool.emplace_back(work);
		work();
		for (auto& t : pool) t.join();
	}
	float sun_at(float x, float z) const { const Spot s = spot(x, z); return (s.a[0].sun * (1 - s.fx) + s.a[1].sun * s.fx) * (1 - s.fz) + (s.b[0].sun * (1 - s.fx) + s.b[1].sun * s.fx) * s.fz; }

	// The box round everything outside that casts a shadow. Most of the land isn't behind any of it.
	float things[6] = { 1e30f, 1e30f, 1e30f, -1e30f, -1e30f, -1e30f };		// low x, y, z, high x, y, z
	float still_things[6] = { 1e30f, 1e30f, 1e30f, -1e30f, -1e30f, -1e30f };	// the same without what can be pushed about (see outdoor_things() in engine.cpp)
	bool behind_things(const Vec3& p, const Vec3& d, float spread) const
	{
		const float from[3] = { p.x, p.y, p.z }, dir[3] = { d.x, d.y, d.z }, reach = std::fabs(p.x - things[0]) + std::fabs(p.z - things[2]) + 4000, m = reach * spread;
		float lo = 0, hi = 1e30f;
		for (int k = 0; k < 3; k++) {
			const float inv = 1 / (std::fabs(dir[k]) < 1e-20f ? 1e-20f : dir[k]), a = (things[k] - m - from[k]) * inv, b = (things[k + 3] + m - from[k]) * inv;
			lo = std::max(lo, std::min(a, b)); hi = std::min(hi, std::max(a, b));
		}
		return lo <= hi;
	}

	Vec3 up_at(const Vec3& p, float& tint) const
	{
		const Spot s = spot(p.x, p.z);
		const float a = (1 - s.fx) * (1 - s.fz), b = s.fx * (1 - s.fz), c = (1 - s.fx) * s.fz, d = s.fx * s.fz;
		tint = s.a[0].tint * a + s.a[1].tint * b + s.b[0].tint * c + s.b[1].tint * d;
		return (s.a[0].up * a + s.a[1].up * b + s.b[0].up * c + s.b[1].up * d).unitary();
	}

	// Is p inside the hill (in the rooms or the tunnel)?
	// Rooms are always inside, even where one pokes up out of the hill (the planetarium's dome).
	std::vector<std::array<float, 6>> rooms_in;		// x0, y0, z0, x1, y1, z1
	bool in_a_room(const Vec3& p) const
	{
		for (const auto& b : rooms_in) if (p.x > b[0] && p.x < b[3] && p.y > b[1] && p.y < b[4] && p.z > b[2] && p.z < b[5]) return true;
		return false;
	}
	bool inside(const Vec3& p) const { return on && p.z > mouth_z && (p.y > y_at(p.x, p.z) || in_a_room(p)); }

	// The mouth is the only way between inside and outside. Does a ray from p, inside, leave through it?
	// `spread`: how much wider to make it for each unit of distance, for a lamp that has a size.
	bool leaves(const Vec3& p, const Vec3& d, float spread) const
	{
		if (d.z >= -1e-6f) return false;
		const float t = (mouth_z - p.z) / d.z, m = spread * t + 0.01f, x = p.x + d.x * t, y = p.y + d.y * t;
		return x > mouth_x0 - m && x < mouth_x1 + m && y > mouth_y0 - m && y < mouth_y1 + m;
	}

	// How much of the light at depth z inside comes from the mouth: 1 at the opening, fading to exactly 0.
	float daylight(float z) const
	{
		const float s = std::max(z - mouth_z, 0.0f) * (1.0f / 130);
		return std::max(1.01f / (1 + s * s) - 0.01f, 0.0f);
	}
};
Ground g_ground;
