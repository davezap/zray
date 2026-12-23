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

// Nearest of a block's triangles between tmin and R, or R if none; `lane` gets which one. Both sides count. (Moller and Trumbore's test.)
static inline float block_nearest(const TriBlock& B, const Vec3& o, const Vec3& r, float tmin, float R, int* lane = nullptr)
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
		if (t > tmin && t < R) { R = t; if (lane) *lane = k; }
	}
	return R;
}

#ifdef ZRAY_SIMD
ZRAY_FN static inline float block_nearest_simd(const TriBlock& B, const Vec3& o, const Vec3& r, float tmin, float R, int* lane = nullptr)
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
	for (; bits; bits &= bits - 1) if (const int k = std::countr_zero(bits); T[k] < R) { R = T[k]; if (lane) *lane = k; }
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
	// WHICH: also which triangle it is.
	template<bool ANY, bool WHICH = false> float walk(const Vec3& o, const Vec3& r, float tmin, float R, int* triangle = nullptr) const
	{
		if (wide.empty()) return R;
		auto flip = [](float x) { return 1 / (std::fabs(x) < 1e-20f ? 1e-20f : x); };
		const Vec3 inv = { flip(r.x), flip(r.y), flip(r.z) };
		struct Wait { int node; float in; } stack[256]; int depth = 0, at = 0;
		for (;;) {
			if (at < 0) {
				int lane = 0;
#ifdef ZRAY_SIMD
				const float t = g_use_simd ? block_nearest_simd(blocks[~at], o, r, tmin, R, WHICH ? &lane : nullptr) : block_nearest(blocks[~at], o, r, tmin, R, WHICH ? &lane : nullptr);
#else
				const float t = block_nearest(blocks[~at], o, r, tmin, R, WHICH ? &lane : nullptr);
#endif
				if (ANY && t < R) return t;
				if constexpr (WHICH) if (t < R) *triangle = ids[static_cast<size_t>(~at) * TRI_LANES + lane];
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

	// Could a line this way from anywhere in a box (its middle, and half its size) meet a triangle? No means no; yes means maybe.
	bool near_way(const Vec3& mid, const Vec3& half, const Vec3& way) const
	{
		if (wide.empty()) return false;
		auto flip = [](float x) { return 1 / (std::fabs(x) < 1e-20f ? 1e-20f : x); };
		const Vec3 inv = { flip(way.x), flip(way.y), flip(way.z) };
		int stack[256], depth = 0; stack[depth++] = 0;
		while (depth) {
			const WideNode& N = wide[stack[--depth]];
			for (int k = 0; k < TRI_LANES; k++) {
				if (N.x0[k] > 1e29f) continue;
				const float x0 = (N.x0[k] - half.x - mid.x) * inv.x, x1 = (N.x1[k] + half.x - mid.x) * inv.x, y0 = (N.y0[k] - half.y - mid.y) * inv.y, y1 = (N.y1[k] + half.y - mid.y) * inv.y, z0 = (N.z0[k] - half.z - mid.z) * inv.z, z1 = (N.z1[k] + half.z - mid.z) * inv.z;
				const float in = std::max(std::max(std::min(x0, x1), std::min(y0, y1)), std::max(std::min(z0, z1), 0.0f)), out = std::min(std::min(std::max(x0, x1), std::max(y0, y1)), std::max(z0, z1));
				if (in > out * 1.00001f) continue;
				if (N.kid[k] < 0) return true;
				stack[depth++] = N.kid[k];
			}
		}
		return false;
	}
#ifdef ZRAY_SIMD
	// How many of n rays (32 at most) from one place meet a triangle between tmin and 1. They all go much the same way, as to a
	// lamp, so they go through the tree together: a box is opened if any of them could meet it. The answer's the same as with walk().
	struct Beam { alignas(64) float x[32], y[32], z[32]; int n = 0; };
	ZRAY_FN int hidden(const Vec3& o, Beam& B, float tmin) const
	{
		if (wide.empty()) return 0;
		auto flip = [](float x) { return 1 / (std::fabs(x) < 1e-20f ? 1e-20f : x); };
		alignas(64) float ix[32], iy[32], iz[32];
		Vec3 lo = { 1e30f, 1e30f, 1e30f }, hi = { -1e30f, -1e30f, -1e30f };
		for (int k = 0; k < 32; k++) {
			if (k >= B.n) { B.x[k] = B.x[0]; B.y[k] = B.y[0]; B.z[k] = B.z[0]; }
			ix[k] = flip(B.x[k]); iy[k] = flip(B.y[k]); iz[k] = flip(B.z[k]);
			lo = { std::min(lo.x, B.x[k]), std::min(lo.y, B.y[k]), std::min(lo.z, B.z[k]) }; hi = { std::max(hi.x, B.x[k]), std::max(hi.y, B.y[k]), std::max(hi.z, B.z[k]) };
		}
		// Along an axis they all go the same way on: the first that any gets in, and the last that any gets out. Along any other: do they spread wide enough by then?
		const bool same[3] = { lo.x > 0 || hi.x < 0, lo.y > 0 || hi.y < 0, lo.z > 0 || hi.z < 0 };
		const float L[3] = { lo.x, lo.y, lo.z }, H[3] = { hi.x, hi.y, hi.z }, O[3] = { o.x, o.y, o.z };
		unsigned left = B.n >= 32 ? ~0u : (1u << B.n) - 1; int count = 0;
		int stack[256], depth = 0; stack[depth++] = 0;
		while (depth) {
			const WideNode& N = wide[stack[--depth]];
			const float* at0[3] = { N.x0, N.y0, N.z0 }, * at1[3] = { N.x1, N.y1, N.z1 };
			vf from = vset(0.0f), to = vset(1.00001f);
			for (int k = 0; k < 3; k++) if (same[k]) {
				const vf a = vsub(vld(at0[k]), vset(O[k])), b = vsub(vld(at1[k]), vset(O[k])), p = vset(1 / L[k]), q = vset(1 / H[k]), ap = vmul(a, p), aq = vmul(a, q), bp = vmul(b, p), bq = vmul(b, q);
				from = vmax(from, vmin(vmin(ap, aq), vmin(bp, bq))); to = vmin(to, vmax(vmax(ap, aq), vmax(bp, bq)));
			}
			to = vmul(to, vset(1.00001f));
			vm on = vle(from, to);
			for (int k = 0; k < 3; k++) if (!same[k]) {
				const vf a = vsub(vld(at0[k]), vset(O[k] + 0.001f)), b = vsub(vld(at1[k]), vset(O[k] - 0.001f));
				on = vand(on, vand(vle(a, vmul(vset(H[k]), to)), vge(b, vmul(vset(L[k]), to))));
			}
			for (unsigned bits = vbits(on); bits; bits &= bits - 1) {
				const int k = std::countr_zero(bits);
				if (N.x0[k] > 1e29f) continue;
				if (N.kid[k] >= 0) { stack[depth++] = N.kid[k]; continue; }
				unsigned meet = 0;		// the rays that go through this box
				for (int r = 0; r < B.n; r += ZRAY_SIMD) {
					const vf x = vld(ix + r), y = vld(iy + r), z = vld(iz + r);
					const vf x0 = vmul(vset(N.x0[k] - o.x), x), x1 = vmul(vset(N.x1[k] - o.x), x), y0 = vmul(vset(N.y0[k] - o.y), y), y1 = vmul(vset(N.y1[k] - o.y), y), z0 = vmul(vset(N.z0[k] - o.z), z), z1 = vmul(vset(N.z1[k] - o.z), z);
					const vf in = vmax(vmax(vmin(x0, x1), vmin(y0, y1)), vmax(vmin(z0, z1), vset(0.0f))), out = vmin(vmin(vmax(x0, x1), vmax(y0, y1)), vmin(vmax(z0, z1), vset(1.0f)));
					meet |= vbits(vle(in, vmul(out, vset(1.00001f)))) << r;
				}
				for (meet &= left; meet; meet &= meet - 1) {
					const int r = std::countr_zero(meet);
					if (block_nearest_simd(blocks[~N.kid[k]], o, { B.x[r], B.y[r], B.z[r] }, tmin, 1.0f) < 1.0f) { left &= ~(1u << r); count++; }
				}
				if (!left) return count;
			}
		}
		return count;
	}
#endif

	// Rays from the eye through a small block of the screen all meet much the same triangles. So find once which groups of
	// triangles any of them could meet, nearest first, and let each ray look through that short list, not the whole tree.
	struct Near { std::vector<WideNode> boxes; std::vector<float> from; };		// from: nothing in these boxes, or any after them, is nearer than this
	// in: four planes through the eye, their fronts facing into the block.
	void gather(const Vec3& eye, const Vec3 (&in)[4], Near& to) const
	{
		struct Found { float d; int node, lane; };
		thread_local std::vector<Found> found; thread_local std::vector<int> stack;
		found.clear(); stack.clear(); to.boxes.clear(); to.from.clear();
		if (wide.empty()) return;
		stack.push_back(0);
		while (!stack.empty()) {
			const int me = stack.back(); stack.pop_back(); const WideNode& N = wide[me];
			float worst[TRI_LANES]; for (float& w : worst) w = 1e30f;
			for (const Vec3& n : in) {
				const float* X = n.x > 0 ? N.x1 : N.x0, * Y = n.y > 0 ? N.y1 : N.y0, * Z = n.z > 0 ? N.z1 : N.z0;
				for (int k = 0; k < TRI_LANES; k++) { const float d = (X[k] - eye.x) * n.x + (Y[k] - eye.y) * n.y + (Z[k] - eye.z) * n.z; worst[k] = std::min(worst[k], d); }
			}
			for (int k = 0; k < TRI_LANES; k++) {
				if (N.x0[k] > 1e29f || worst[k] < -0.001f) continue;		// an empty slot, or outside
				if (N.kid[k] >= 0) { stack.push_back(N.kid[k]); continue; }
				const float x = std::max(std::max(N.x0[k] - eye.x, eye.x - N.x1[k]), 0.0f), y = std::max(std::max(N.y0[k] - eye.y, eye.y - N.y1[k]), 0.0f), z = std::max(std::max(N.z0[k] - eye.z, eye.z - N.z1[k]), 0.0f);
				found.push_back({ std::sqrt(x * x + y * y + z * z) * 0.9999f, me, k });
			}
		}
		std::sort(found.begin(), found.end(), [](const Found& a, const Found& b) { return a.d != b.d ? a.d < b.d : a.node != b.node ? a.node < b.node : a.lane < b.lane; });
		for (size_t f = 0; f < found.size(); f += TRI_LANES) {
			WideNode& G = to.boxes.emplace_back(); to.from.push_back(found[f].d);
			for (int k = 0; k < TRI_LANES; k++) {
				if (f + k >= found.size()) { G.x0[k] = G.x1[k] = G.y0[k] = G.y1[k] = G.z0[k] = G.z1[k] = 1e30f; G.kid[k] = 0; continue; }
				const WideNode& N = wide[found[f + k].node]; const int l = found[f + k].lane;
				G.x0[k] = N.x0[l]; G.x1[k] = N.x1[l]; G.y0[k] = N.y0[l]; G.y1[k] = N.y1[l]; G.z0[k] = N.z0[l]; G.z1[k] = N.z1[l]; G.kid[k] = N.kid[l];
			}
		}
	}
	// The same for a smaller block inside the one `all` was made for. What's left is still in order, nearest first.
	static void narrow(const Near& all, const Vec3& eye, const Vec3 (&in)[4], Near& to)
	{
		to.boxes.clear(); to.from.clear(); int n = TRI_LANES;
		for (const WideNode& N : all.boxes) {
			float worst[TRI_LANES]; for (float& w : worst) w = 1e30f;
			for (const Vec3& p : in) {
				const float* X = p.x > 0 ? N.x1 : N.x0, * Y = p.y > 0 ? N.y1 : N.y0, * Z = p.z > 0 ? N.z1 : N.z0;
				for (int k = 0; k < TRI_LANES; k++) { const float d = (X[k] - eye.x) * p.x + (Y[k] - eye.y) * p.y + (Z[k] - eye.z) * p.z; worst[k] = std::min(worst[k], d); }
			}
			for (int k = 0; k < TRI_LANES; k++) {
				if (N.x0[k] > 1e29f || worst[k] < -0.001f) continue;
				if (n == TRI_LANES) {
					const float x = std::max(std::max(N.x0[k] - eye.x, eye.x - N.x1[k]), 0.0f), y = std::max(std::max(N.y0[k] - eye.y, eye.y - N.y1[k]), 0.0f), z = std::max(std::max(N.z0[k] - eye.z, eye.z - N.z1[k]), 0.0f);
					WideNode& E = to.boxes.emplace_back(); to.from.push_back(std::sqrt(x * x + y * y + z * z) * 0.9999f); n = 0;
					for (int l = 0; l < TRI_LANES; l++) { E.x0[l] = E.x1[l] = E.y0[l] = E.y1[l] = E.z0[l] = E.z1[l] = 1e30f; E.kid[l] = 0; }
				}
				WideNode& G = to.boxes.back();
				G.x0[n] = N.x0[k]; G.x1[n] = N.x1[k]; G.y0[n] = N.y0[k]; G.y1[n] = N.y1[k]; G.z0[n] = N.z0[k]; G.z1[n] = N.z1[k]; G.kid[n++] = N.kid[k];
			}
		}
	}
	// As walk<false, true>, for a ray through the block of the screen that `list` was made for.
	float look(const Near& list, const Vec3& o, const Vec3& r, float tmin, float R, int* triangle) const
	{
		auto flip = [](float x) { return 1 / (std::fabs(x) < 1e-20f ? 1e-20f : x); };
		const Vec3 inv = { flip(r.x), flip(r.y), flip(r.z) };
		for (size_t g = 0; g < list.boxes.size() && list.from[g] < R; g++) {
			const WideNode& N = list.boxes[g];
			alignas(64) float in[TRI_LANES];
#ifdef ZRAY_SIMD
			unsigned bits = g_use_simd ? boxes_simd(N, o, inv, R, in) : boxes(N, o, inv, R, in);
#else
			unsigned bits = boxes(N, o, inv, R, in);
#endif
			while (bits) {
				int k = std::countr_zero(bits);
				for (unsigned b = bits & (bits - 1); b; b &= b - 1) if (const int j = std::countr_zero(b); in[j] < in[k]) k = j;
				bits &= ~(1u << k);
				if (in[k] >= R) break;
				const int at = ~N.kid[k]; int lane = 0;
#ifdef ZRAY_SIMD
				const float t = g_use_simd ? block_nearest_simd(blocks[at], o, r, tmin, R, &lane) : block_nearest(blocks[at], o, r, tmin, R, &lane);
#else
				const float t = block_nearest(blocks[at], o, r, tmin, R, &lane);
#endif
				if (t < R) { *triangle = ids[static_cast<size_t>(at) * TRI_LANES + lane]; R = t; }
			}
		}
		return R;
	}
};

#include <thread>
#include "cliff.h"
#include "khazneh.h"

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
	int rock = -1;		// the cliff's picture
	static constexpr float ROCK_SIZE = 460;		// and how big a piece of cliff it covers
	Cliff cliff;		// a wall of rock where the hill would start, instead of a hill
	Carved carved;		// the front carved in it, and the broken rocks lying about
	int rocks = 0; std::vector<std::array<float, 4>> clear;		// how many, and where none may lie: x0, z0, x1, z1
	Vec3 tone = { 1, 1, 1 };		// the colour of the rock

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
		if (cliff.on) return land;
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
		if (cliff.on) {
			cliff.build(meadow[0] - 1300, meadow[1] + 1300, far_, tris);
			carved = Carved(); carved.mid = (mouth_x0 + mouth_x1) / 2; carved.level = level; carved.back = mouth_z - 1; carved.front();
			carved.strew(rocks, [&](float x, float z, float r) { for (const auto& b : clear) if (x > b[0] - r && x < b[2] + r && z > b[1] - r && z < b[3] + r) return false; return true; },
				[&](float x) { return cliff.stop_at(x, 10); }, [&](float x, float z) { return y_at(x, z); });
			carved.add_to(tris);
		}
		auto at = [&](int i, int j) { return Vec3{ xs[i], corners[static_cast<size_t>(j) * W + i].y, zs[j] }; };
		for (int j = 0; j + 1 < H; j++) for (int i = 0; i + 1 < W; i++) {
			if (cliff.on && zs[j] >= mouth_z) continue;		// that's inside the rock
			if (zs[j] == mouth_z && xs[i] >= mouth_x0 && xs[i + 1] <= mouth_x1) continue;		// the way in
			if (xs[i] >= meadow[0] + cell && xs[i + 1] <= meadow[1] - cell && zs[j] >= meadow[2] + cell && zs[j + 1] <= meadow[3] - cell) continue;	// the lawn is one flat panel, which is quicker
			tris.push_back({ at(i, j), at(i + 1, j), at(i, j + 1) }); tris.push_back({ at(i + 1, j + 1), at(i, j + 1), at(i + 1, j) });
		}
		triangles = static_cast<int>(tris.size());
		tree.build(tris);
		open_up();
	}
	// How much of what's round it each corner of the carving can see: that's what makes the hollows dark.
	void open_up()
	{
		const size_t n = carved.corners.size(); const unsigned many = std::max(1u, std::thread::hardware_concurrency()); std::vector<std::thread> crew;
		for (unsigned w = 0; w < many; w++) crew.emplace_back([&, w] {
			for (size_t k = w; k < n; k += many) {
				auto& c = carved.corners[k]; const Vec3 a = (std::fabs(c.out.y) < 0.9f ? Vec3{ 0,1,0 } : Vec3{ 1,0,0 }).cross_product(c.out).unitary(), b = c.out.cross_product(a); int got = 0;
				for (int q = 0; q < 24; q++) { const float t = q * 2.399963f, s = std::sqrt((q + 0.5f) / 24), u = std::sqrt(1 - s * s); got += tree.walk<true>(c.at + c.out * 1.5f, a * (s * std::cos(t)) + b * (s * std::sin(t)) + c.out * u, 0.01f, 260) == 260; }
				c.open = got / 24.0f;
			}
		});
		for (auto& t : crew) t.join();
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
	// The hills' own shadows, worked out at the grid corners and blended between them. Each is worked out the first time it's
	// asked for after the sun moves, by whichever thread wants it: there are a lot of corners, and only some are ever seen.
	Vec3 sun_way = { 0,-1,0 }, sun_side = { 1,0,0 }, sun_top = { 0,0,1 }; float sun_wide = 0;
	void shade_hills(const Vec3& to_sun, float sun_angle)
	{
		sun_way = to_sun; sun_side = Vec3{ -to_sun.z, 0, to_sun.x }.unitary(); sun_top = sun_side.cross_product(to_sun); sun_wide = sun_angle * 0.7f;
		for (Corner& c : corners) c.sun = -1;
		for (auto& c : cliff.corners) c.sun = -1;
	}
	float corner_sun(const Corner& k) const { const size_t n = static_cast<size_t>(&k - corners.data()); return corner_sun(k.sun, Vec3{ xs[n % xs.size()], k.y, zs[n / xs.size()] } + k.up * 4.0f); }
	float corner_sun(const float& sun, const Vec3& p) const
	{
		std::atomic_ref<float> kept(const_cast<float&>(sun));
		float s = kept.load(std::memory_order_relaxed);
		if (s >= 0) return s;
		int open = 0;
		for (int q = 0; q < 4; q++) {	// four spots on the sun's disc
			const float a = q * 1.5707963f + 0.6f;
			open += tree.walk<true>(p, (sun_way + sun_side * (std::cos(a) * sun_wide) + sun_top * (std::sin(a) * sun_wide)).unitary(), 0.01f, 1e30f) == 1e30f;
		}
		s = open * 0.25f; kept.store(s, std::memory_order_relaxed);		// two threads may both work it out: they get the same answer
		return s;
	}
	// Is this spot, on the ground or the rock, on the rock?
	struct Rock { bool on = false, cut = false; Cliff::Spot s; Vec3 up; float tint = 1, green = 0; };
	Rock rock_at(const Vec3& p, int tri = -1) const		// tri: the triangle it's on, if that's known: the cliff's come first in the tree
	{
		Rock k; if (!cliff.on) return k;
		k.s = cliff.spot(p.x, p.y); const float w[4] = { (1 - k.s.fx) * (1 - k.s.fy), k.s.fx * (1 - k.s.fy), (1 - k.s.fx) * k.s.fy, k.s.fx * k.s.fy };
		const Cliff::Corner* c[4] = { k.s.a, k.s.a + 1, k.s.b, k.s.b + 1 };
		const float z = c[0]->at.z * w[0] + c[1]->at.z * w[1] + c[2]->at.z * w[2] + c[3]->at.z * w[3], off = std::fabs(z - p.z);
		k.on = tri >= 0 && off < 60 ? tri < carved.first : off < 0.01f || off < std::fabs(y_at(p.x, p.z) - p.y); if (!k.on) return k;
		k.up = { 0,0,0 }; k.tint = 0;
		for (int q = 0; q < 4; q++) { k.up = k.up + c[q]->up * w[q]; k.tint += c[q]->tint * w[q]; k.green += c[q]->green * w[q]; }
		k.up = k.up.unitary();
		return k;
	}
	// The same for a spot on the carving or a broken rock, which is on this triangle of the tree (or isn't, if the ray that found it wasn't this one).
	bool carved_at(const Vec3& p, int tri, Rock& k) const
	{
		tri -= carved.first; if (tri < 0 || tri >= static_cast<int>(carved.tris.size())) return false;
		const auto& t = carved.tris[tri]; const Carved::Corner& a = carved.corners[t[0]], & b = carved.corners[t[1]], & c = carved.corners[t[2]];
		const Vec3 u = b.at - a.at, v = c.at - a.at, q = p - a.at; const float uu = u.dot(u), uv = u.dot(v), vv = v.dot(v), d = uu * vv - uv * uv; if (d < 1e-12f) return false;
		const float qu = q.dot(u), qv = q.dot(v), x = std::min(std::max((vv * qu - uv * qv) / d, 0.0f), 1.0f), y = std::min(std::max((uu * qv - uv * qu) / d, 0.0f), 1.0f), z = std::max(1 - x - y, 0.0f);
		const Vec3 off = a.at * z + b.at * x + c.at * y - p; if (off.dot(off) > 4) return false;
		k.on = k.cut = true; k.green = 0; k.up = (a.out * z + b.out * x + c.out * y).unitary(); k.tint = 0.42f + 0.63f * (a.open * z + b.open * x + c.open * y);
		return true;
	}
	bool sunlit(const Vec3& p, const Vec3& up) const { return tree.walk<true>(p + up * 1.0f, sun_way, 0.01f, 1e30f) == 1e30f; }		// asked for one spot at a time: sharp, as the sun's shadows are close to
	float sun_on(const Rock& k) const { return Cliff::mix(k.s, [&](const Cliff::Corner& c) { return corner_sun(c.sun, c.at + c.up * 6.0f); }); }
	bool on_rock(const Vec3& p) const { return cliff.on && std::fabs(cliff.z_at(p.x, p.y) - p.z) < std::fabs(y_at(p.x, p.z) - p.y); }
	float sun_at(const Vec3& p) const { return on_rock(p) ? Cliff::mix(cliff.spot(p.x, p.y), [&](const Cliff::Corner& c) { return corner_sun(c.sun, c.at + c.up * 6.0f); }) : sun_at(p.x, p.z); }
	float sun_at(float x, float z) const { const Spot s = spot(x, z); return (corner_sun(s.a[0]) * (1 - s.fx) + corner_sun(s.a[1]) * s.fx) * (1 - s.fz) + (corner_sun(s.b[0]) * (1 - s.fx) + corner_sun(s.b[1]) * s.fx) * s.fz; }

	// The box round everything outside that casts a shadow. Most of the land isn't behind any of it.
	float things[6] = { 1e30f, 1e30f, 1e30f, -1e30f, -1e30f, -1e30f };		// low x, y, z, high x, y, z
	float still_things[6] = { 1e30f, 1e30f, 1e30f, -1e30f, -1e30f, -1e30f };	// the same without what can be pushed about (see outdoor_things() in engine.cpp)
	bool restless = false;		// something out there is rolling about, and isn't in the box
	std::vector<std::array<float, 6>> tall;		// a tree has a box of its own, or the one round everything would be far too big
	bool behind_things(const Vec3& p, const Vec3& d, float spread) const
	{
		if (d.y < 0) {		// up past the top of it all, there's nothing between you and the sun
			float top = things[1]; for (const auto& b : tall) top = std::min(top, b[1]);
			if (p.y < top - (std::fabs(p.x - things[0]) + std::fabs(p.z - things[2]) + 4000 * (1 + static_cast<float>(tall.size()))) * spread) return false;
		}
		if (behind(things, p, d, spread)) return true;
		for (const auto& b : tall) if (behind(b.data(), p, d, spread)) return true;
		return false;
	}
	static bool behind(const float* things, const Vec3& p, const Vec3& d, float spread)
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
		if (on_rock(p)) { const Cliff::Spot s = cliff.spot(p.x, p.y); tint = Cliff::mix(s, [](const Cliff::Corner& c) { return c.tint; }); return Cliff::mix(s, [](const Cliff::Corner& c) { return c.up; }).unitary(); }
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
	bool one_room(const Vec3& lo, const Vec3& hi) const		// is all of this box in one room?
	{
		for (const auto& b : rooms_in) if (lo.x > b[0] && hi.x < b[3] && lo.y > b[1] && hi.y < b[4] && lo.z > b[2] && hi.z < b[5]) return true;
		return false;
	}
	bool inside(const Vec3& p) const { return on && p.z > mouth_z && (cliff.on ? p.z > cliff.z_at(p.x, p.y) || in_a_room(p) : p.y > y_at(p.x, p.z) || in_a_room(p)); }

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
