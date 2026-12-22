#pragma once
// ---- Light that soaks in ----------------------------------------------------------------------------
// Marble, wax and skin aren't lit only where light lands on them. Some of it goes in, bounces about, and comes out a little
// way off. So shadows on them have soft, warm edges, and thin parts (an ear, a nostril) glow when a lamp is behind them.
// Included by engine.cpp, before shade(). It's for smooth meshes (mesh.h) with a material that has "scatter".
//
// Following that light would take thousands of rays for each pixel. But neither a statue nor its lamps move, so it's
// worked out beforehand, at every corner of the mesh, and drawing it is only blending three corners:
//   1. How much of each lamp lands on every corner, its shadow included.
//   2. How much of that comes out at every other corner. It depends only on how far apart they are, in a straight line
//      through the stone, by a formula from Jensen and others (2001, "A Practical Model for Subsurface Light Transport",
//      the "dipole"). Red gets further through marble than blue. Corners far away are taken in bunches (a tree of them).
// Light adds up, so it's kept for each lamp on its own, in white: a lamp can be switched or change colour for nothing.
//
// Things you can push, and doors, are left out of it. They're looked for live, at rest or not, so nothing changes when they
// stop. If a lamp is moved it's worked out again, there and then. The one lamp that goes about with you doesn't soak in at all.
//
// `scatter` is how many times further than in real marble the light goes. In a real head it's only some millimetres.
const float SCATTER_MM = 16;		// one unit of length, in millimetres: your eyes are 100 above the floor
bool g_option_scatter = true;

struct ScatterLaw		// for one colour
{
	float s, zr, zv, whole;		// in millimetres
	void set(float out, float in) {		// how much of the light is turned aside, and lost, per millimetre
		const float all = std::max(in + out, 1e-4f), A = 3.96f;			// A: light on its way out may be turned back at the surface (for 1.5, as marble bends it)
		s = std::sqrt(3 * std::max(in, 1e-6f) * all); zr = 1 / all; zv = zr * (1 + 4 * A / 3);
		whole = 2 * 3.14159265f * (std::exp(-s * zr) + std::exp(-s * zv));		// what an endless flat face gives back
	}
	float at(float d2) const {			// this far off, for each square millimetre that's lit. Adds up to 1 over a flat face
		const float r = std::sqrt(d2 + zr * zr), v = std::sqrt(d2 + zv * zv);
		return (zr * (1 + s * r) * std::exp(-s * r) / (r * r * r) + zv * (1 + s * v) * std::exp(-s * v) / (v * v * v)) / whole;
	}
	float disc(float d2) const {		// from all of a disc round the spot itself
		const float r = std::sqrt(d2 + zr * zr), v = std::sqrt(d2 + zv * zv);
		return 1 - 2 * 3.14159265f * (zr * std::exp(-s * r) / r + zv * std::exp(-s * v) / v) / whole;
	}
};

struct ScatterTree
{
	struct Node { Vec3 at, out; float area, wide; int from, to, kid, one = 0; };		// kid: the first of its two halves, 0 = none. one: the corner nearest its middle
	std::vector<Node> nodes; std::vector<int> order; std::vector<float> area;		// area: each corner's share of the faces round it
	std::vector<int> same;		// per corner: the first one in the same place. Where the mesh's picture has a seam there are two, and they count as one
	void build(const SmoothMesh& M)
	{
		area.assign(M.corners.size(), 0.0f); order.clear(); nodes.clear(); same.clear();
		std::map<std::array<float, 3>, int> spots;
		for (const auto& c : M.corners) same.push_back(spots.try_emplace({ c.at.x, c.at.y, c.at.z }, static_cast<int>(same.size())).first->second);
		for (const auto& t : M.tris) { const Vec3 a = M.corners[t[0]].at; const float A = Vec3(M.corners[t[1]].at - a).cross_product(M.corners[t[2]].at - a).length() / 6; for (int k : t) area[same[k]] += A; }
		for (int k = 0; k < static_cast<int>(area.size()); k++) if (area[k] > 0) order.push_back(k);
		if (order.empty()) return;
		nodes.push_back({ {}, {}, 0, 0, 0, static_cast<int>(order.size()), 0 });
		for (size_t n = 0; n < nodes.size(); n++) {
			Node N = nodes[n]; Vec3 lo = { 1e30f, 1e30f, 1e30f }, hi = lo * -1.0f, at = { 0,0,0 }, out = { 0,0,0 }; float all = 0;
			for (int k = N.from; k < N.to; k++) {
				const auto& c = M.corners[order[k]]; const float w = area[order[k]];
				at = at + c.at * w; out = out + c.out * w; all += w;
				lo = { std::min(lo.x, c.at.x), std::min(lo.y, c.at.y), std::min(lo.z, c.at.z) }; hi = { std::max(hi.x, c.at.x), std::max(hi.y, c.at.y), std::max(hi.z, c.at.z) };
			}
			N.at = at * (1 / all); float near_ = 1e30f;
			for (int k = N.from; k < N.to; k++) { const Vec3 e = M.corners[order[k]].at - N.at; if (const float e2 = e.dot(e); e2 < near_) { near_ = e2; N.one = order[k]; } }
			N.out = out * (1 / all); N.area = all; N.wide = Vec3(hi - lo).length() * 0.5f;
			if (N.to - N.from > 6) {
				const Vec3 d = hi - lo; const int axis = d.x >= d.y && d.x >= d.z ? 0 : d.y >= d.z ? 1 : 2, mid = (N.from + N.to) / 2;
				auto on = [&](int k) { const Vec3& p = M.corners[k].at; return axis == 0 ? p.x : axis == 1 ? p.y : p.z; };
				std::nth_element(order.begin() + N.from, order.begin() + mid, order.begin() + N.to, [&](int a, int b) { const float x = on(a), y = on(b); return x != y ? x < y : a < b; });
				N.kid = static_cast<int>(nodes.size());
				nodes.push_back({ {}, {}, 0, 0, N.from, mid, 0 }); nodes.push_back({ {}, {}, 0, 0, mid, N.to, 0 });
			}
			nodes[n] = N;
		}
	}
};

// What can move, and is left out of what's kept.
static bool scatter_live(const ZRay_Object& o) { return is_dynamic_object(&o) || o.movable || o.moving || o.block >= 0; }

static void scatter_threads(size_t n, const std::function<void(size_t)>& work)		// all the threads there are, a few hundred at a time
{
	std::atomic<size_t> next(0); std::vector<std::thread> pool;
	for (unsigned k = 0; k < std::max(1u, std::thread::hardware_concurrency()); k++) pool.emplace_back([&]() { for (size_t a; (a = next.fetch_add(256)) < n;) for (size_t i = a; i < std::min(a + 256, n); i++) work(i); });
	for (auto& th : pool) th.join();
}

// How much of a lamp lands on each corner.
static void scatter_lit(const SmoothMesh& M, const ZRay_Object& self, const Light& L, std::vector<float>& lit)
{
	const float lamp = L.size * g_soft_shadows; const bool sun = L.Type == 3;
	const Vec3 mid = M.middle() - L.s; const float R = M.radius(), far_ = mid.length();
	std::vector<ShadowPlane> walls; std::vector<const ZRay_Object*> balls;
	for (auto& o : g_objects) {
		if (!o.casts_shadows || !o.shades || o.pType == 3 || o.material.glass > 0 || scatter_live(o) || (sun && g_ground.on && o.indoors != self.indoors)) continue;
		if (o.pType == 1) {
			const Vec3 sr = o.s - L.s; const float D1 = sr.dot(o.nu);
			if (D1 < 0 || D1 > mid.dot(o.nu) + R) continue;		// its back is to the lamp, or it's behind the mesh
			walls.push_back(ShadowPlane(&o, sr, D1));
		}
		else {
			const Vec3 d = o.s - L.s; const float t = std::min(std::max(d.dot(mid) / std::max(far_ * far_, 1e-6f), 0.0f), 1.0f), wide = std::sqrt(o.radius_squared) + std::max(R, lamp);
			const Vec3 off = d - mid * t;
			if (off.dot(off) < wide * wide) balls.push_back(&o);
		}
	}
	lit.assign(M.corners.size(), 0.0f);
	scatter_threads(M.corners.size(), [&](size_t k) {
		const auto& c = M.corners[k];
		float F = lamp_on(L, c.at, c.out * -1);
		if (F <= 0) return;
		if (sun && g_ground.on && (self.indoors ? sun_shut_out(c.at, lamp / SUN_FAR) : sun_behind_hill(c.at))) return;
		if (g_option_shadows) {
			const Vec3 r = c.at + c.out * 0.6f - L.s; const float len = r.length(); float hidden = 0;		// clear of its own surface
			for (const ShadowPlane& P : walls) if ((hidden += lamp > 0 ? plane_cover(P, r, lamp) : shadow_plane_hit(P, r) ? 1.0f : 0.0f) >= 1) return;
			for (auto* b : balls) if ((hidden += lamp > 0 ? sphere_cover(b, L.s, r, len, lamp) : shadow_sphere_hit(b, L.s, r, len) ? 1.0f : 0.0f) >= 1) return;
			F *= 1 - hidden;
		}
		lit[k] = F;
	});
}

// How far the straight line between two corners goes through air, when it sets off into the stone from at least one of them: out of one
// curl of hair and into the next. (When it doesn't from either, see stone() below.)
static float scatter_air(const SmoothMesh& M, const SmoothMesh::Corner& a, const SmoothMesh::Corner& b)
{
	const Vec3 p = a.at - a.out * 0.05f, q = b.at - b.out * 0.05f, d = q - p; const bool from_a = a.out.dot(d) <= 0, from_b = b.out.dot(d) >= 0;
	if (!from_a && !from_b) return 0;
	const float in = from_a ? M.tree.walk<false>(p, d, 1e-4f, 1.0f) : 0; if (in >= 1) return 0;
	const float back = from_b ? M.tree.walk<false>(q, d * -1, 1e-4f, 1.0f) : 0; if (back >= 1) return 0;
	return std::max(1 - in - back, 0.0f) * d.length();
}
static float scatter_solid(float air) { return 1 - std::min(std::max((air - 0.3f) / 0.9f, 0.0f), 1.0f); }		// up to about a triangle's width is only the mesh's own roughness

// What comes out at each corner, from what lands on all of them: several lots at once, as most of the work is the same.
static void scatter_out(const SmoothMesh& M, const ScatterTree& T, const Material& m, const std::vector<const std::vector<float>*>& in, const std::vector<std::vector<Rgb4>*>& out)
{
	const size_t lots = in.size(); const float mm = SCATTER_MM / m.scatter; ScatterLaw law[3];
	for (int c = 0; c < 3; c++) law[c].set(m.scattering[c], m.absorbing[c]);
	const float end = 9 / (std::min(law[0].s, std::min(law[1].s, law[2].s)) * mm);		// beyond this there's next to nothing
	std::vector<float> sums(T.nodes.size() * lots);			// per bunch: how much is lit, times its area
	for (size_t n = T.nodes.size(); n-- > 0;) for (size_t l = 0; l < lots; l++) {
		const auto& N = T.nodes[n]; float s = 0;
		if (N.kid) s = sums[N.kid * lots + l] + sums[(N.kid + 1) * lots + l];
		else for (int k = N.from; k < N.to; k++) s += (*in[l])[T.order[k]] * T.area[T.order[k]];
		sums[n * lots + l] = s;
	}
	for (auto* o : out) o->assign(M.corners.size(), Rgb4());
	scatter_threads(M.corners.size(), [&](size_t me) {
		if (T.same[me] != static_cast<int>(me)) return;
		const Vec3 p = M.corners[me].at, up = M.corners[me].out;
		// Two faces that look at each other have air between them, not stone: a chin and a neck. Light doesn't soak across that.
		auto stone = [&](const Vec3& d, float len, const Vec3& other) { return 1 - std::max(up.dot(d) / len, 0.0f) * std::max(-other.dot(d) / len, 0.0f); };
		// An average, really: divided by what it would be with everything lit. So where the corners are far apart, or bunched, doesn't show.
		float all[3] = { 0,0,0 };
		int stack[64], top = 0; stack[top++] = 0;
		while (top) {
			const int n = stack[--top]; const auto& N = T.nodes[n]; const Vec3 d = N.at - p; const float len = d.length();
			if (len - N.wide > end) continue;
			if (len > N.wide * 3 && len > 1e-3f) {
				const float d2 = len * len * mm * mm; float air = stone(d, len, N.out);
				if (law[0].at(d2) * N.area * mm * mm > 2e-4f) air *= scatter_solid(scatter_air(M, M.corners[me], M.corners[N.one]));
				float w[3]; for (int c = 0; c < 3; c++) { w[c] = law[c].at(d2) * air * mm * mm; all[c] += w[c] * N.area; }
				for (size_t l = 0; l < lots; l++) if (const float s = sums[n * lots + l]; s > 0) for (int c = 0; c < 3; c++) (*out[l])[me].c[c] += w[c] * s;
				continue;
			}
			if (N.kid) { stack[top++] = N.kid; stack[top++] = N.kid + 1; continue; }
			for (int k = N.from; k < N.to; k++) {
				const int q = T.order[k]; const Vec3 e = M.corners[q].at - p; const float far_ = e.length(), A = T.area[q] * mm * mm;
				const bool own = q == static_cast<int>(me);
				float air = own ? 1 : stone(e, far_, M.corners[q].out);
				if (far_ > 0.5f && law[0].at(far_ * far_ * mm * mm) * A > 2e-5f) air *= scatter_solid(scatter_air(M, M.corners[me], M.corners[q]));
				float w[3]; for (int c = 0; c < 3; c++) { w[c] = own ? law[c].disc(A / 3.14159265f) : law[c].at(far_ * far_ * mm * mm) * A * air; all[c] += w[c]; }
				for (size_t l = 0; l < lots; l++) if (const float s = (*in[l])[q]; s > 0) for (int c = 0; c < 3; c++) (*out[l])[me].c[c] += w[c] * s;
			}
		}
		for (auto* o : out) for (int c = 0; c < 3; c++) (*o)[me].c[c] /= std::max(all[c], 1e-6f);
	});
	for (auto* o : out) for (size_t k = 0; k < o->size(); k++) (*o)[k] = (*o)[T.same[k]];
}

static bool scatter_reaches(const SmoothMesh& M, const Light& L, bool in)
{
	if (L.Type == 3 && g_ground.on && in && g_ground.daylight(std::min(M.lo.z, M.hi.z)) <= 0 && g_ground.daylight(M.hi.z) <= 0) return false;		// the sun doesn't get deep into the hill
	if (L.reach <= 0) return true;
	const Vec3 off = { std::max(std::max(M.lo.x - L.s.x, L.s.x - M.hi.x), 0.0f), std::max(std::max(M.lo.y - L.s.y, L.s.y - M.hi.y), 0.0f), std::max(std::max(M.lo.z - L.s.z, L.s.z - M.hi.z), 0.0f) };
	return off.dot(off) < L.reach * L.reach;
}

#ifdef ZRAY_SCATTER_CHECK		// for bloom_t's "leaks": some corners again, with every pair on its own, and none whose line goes through air
void scatter_check()
{
	for (auto& o : g_objects) if (o.smooth >= 0 && o.material.scatter > 0) {
		const SmoothMesh& M = *g_smooth[o.smooth]; const float mm = SCATTER_MM / o.material.scatter; ScatterLaw law; law.set(o.material.scattering[0], o.material.absorbing[0]);
		for (size_t l = 0; l < g_lights.size(); l++) if (!M.soaked[l].light.empty()) {
			std::vector<float> E; scatter_lit(M, o, g_lights[l], E); const float most = *std::max_element(E.begin(), E.end());
			std::vector<float> by, plain; std::mutex lock;
			scatter_threads(M.corners.size() / 40, [&](size_t k) {
				const size_t me = k * 40; if (M.soak->same[me] != static_cast<int>(me)) return;
				const auto& C = M.corners[me]; float sum = 0, all = 0, bare = 0, bare_all = 0;
				for (int q : M.soak->order) {
					const auto& D = M.corners[q]; const Vec3 e = D.at - C.at; const float d2 = e.dot(e), len = std::sqrt(d2), A = M.soak->area[q] * mm * mm; const bool own = q == static_cast<int>(me);
					if (d2 > 1600) continue;
					const float w = own ? law.disc(A / 3.14159265f) : law.at(d2 * mm * mm) * A * (1 - std::max(C.out.dot(e) / len, 0.0f) * std::max(-D.out.dot(e) / len, 0.0f));
					bare += w * E[q]; bare_all += w;
					if (own || scatter_air(M, C, D) < 0.75f) { sum += w * E[q]; all += w; }
				}
				std::lock_guard g(lock); by.push_back((M.soaked[l].light[me].c[0] - sum / all) / most); plain.push_back((bare / bare_all - sum / all) / most);
			});
			for (auto* v : { &plain, &by }) { std::sort(v->begin(), v->end()); double s = 0; for (float x : *v) s += x; printf("lamp %zu, %s: brighter by %.4f on average; 99 in 100 by less than %.3f, 999 in 1000 %.3f, most %.3f; darker at most %.3f (1 = the brightest spot)\n", l, v == &by ? "as drawn " : "before        ", s / v->size(), (*v)[v->size() * 99 / 100], (*v)[v->size() * 999 / 1000], v->back(), v->front()); }
		}
	}
}
#endif

// While the threads that draw wait: anything new, or changed, is worked out. At the start that's all of it.
static void scatter_tick(bool say = false)
{
	if (g_option_scatter) for (auto& o : g_objects) if (o.smooth >= 0 && o.material.scatter > 0) {
		SmoothMesh& M = *g_smooth[o.smooth]; const auto t0 = std::chrono::steady_clock::now();
		if (!M.soak) { M.soak = std::make_shared<ScatterTree>(); M.soak->build(M); M.soaked.resize(g_lights.size()); }
		std::vector<std::vector<float>> lit; std::vector<std::vector<Rgb4>*> to;
		for (size_t l = 1; l < g_lights.size(); l++) {		// not the first: it goes with the camera
			const Light& L = g_lights[l]; auto& S = M.soaked[l];
			if (!L.Enabled || (S.soft == g_soft_shadows && S.shadows == g_option_shadows && S.from.x == L.s.x && S.from.y == L.s.y && S.from.z == L.s.z)) continue;
			S.soft = g_soft_shadows; S.shadows = g_option_shadows; S.from = L.s; S.light.clear();
			if (!scatter_reaches(M, L, o.indoors)) continue;
			std::vector<float> E; scatter_lit(M, o, L, E);
			if (std::all_of(E.begin(), E.end(), [](float e) { return e <= 0; })) continue;
			lit.push_back(std::move(E)); to.push_back(&S.light);
		}
		const bool first = M.soaked_open.empty(); if (first) { lit.push_back(M.open); to.push_back(&M.soaked_open); }		// light from all round soaks in too
		if (lit.empty()) continue;
		const auto t1 = std::chrono::steady_clock::now();
		std::vector<const std::vector<float>*> in; for (auto& e : lit) in.push_back(&e);
		scatter_out(M, *M.soak, o.material, in, to);
		if (say) SDL_Log("light that soaks in: %zu corners, %zu lamps, %.1f MB, %.0f + %.0f ms", M.corners.size(), lit.size() - first, lit.size() * M.corners.size() * sizeof(Rgb4) / 1048576.0,
			std::chrono::duration<double, std::milli>(t1 - t0).count(), std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t1).count());
	}
}

// Once a frame, for each one that's in view: what could be in the way that moves.
static void scatter_look(const ZRay_Object& o)
{
	SmoothMesh& M = *g_smooth[o.smooth]; M.passers.assign(g_lights_active.size(), {});
	const Vec3 mid = M.middle(); const float R = M.radius();
	for (auto& q : g_objects) {
		if (!(scatter_live(q) || (q.material.glass > 0 && q.pType == 2 && g_option_glass)) || !q.casts_shadows || !q.shades) continue;
		const Vec3 c = q.pType == 1 ? q.s + (q.dA + q.dB) * 0.5f : q.s; const float r = q.pType == 1 ? (q.dA_len + q.dB_len) * 0.5f : std::sqrt(q.radius_squared);
		for (size_t li = 0; li < g_lights_active.size(); li++) {
			const Light& L = *g_lights_active[li]; const Vec3 to = mid - L.s, d = c - L.s;
			if (L.Type == 3 && q.indoors && !o.indoors) continue;		// it's inside the hill
			const float t = std::min(std::max(d.dot(to) / std::max(to.dot(to), 1e-6f), 0.0f), 1.0f), wide = r + (L.Type == 3 ? R + L.size * g_soft_shadows * (1 - t) : std::max(R, L.size * g_soft_shadows)); const Vec3 off = d - to * t;
			if (off.dot(off) < wide * wide && (q.pType != 1 || (q.s - L.s).dot(q.nu) >= 0)) M.passers[li].push_back(&q);
		}
	}
}
static float scatter_pass(const SmoothMesh& M, size_t li, const Light& L, const Vec3& r, float len, bool through_glass)
{
	const float lamp = L.size * g_soft_shadows; float hidden = 0, glass = 1;
	for (auto* q : M.passers[li]) {
		if (q->pType == 1) { const Vec3 sr = q->s - L.s; const ShadowPlane P(const_cast<ZRay_Object*>(q), sr, sr.dot(q->nu)); hidden += lamp > 0 ? plane_cover(P, r, lamp) : shadow_plane_hit(P, r) ? 1.0f : 0.0f; }
		else if (q->material.glass > 0) glass *= !through_glass ? 1 : glass_light(q, L.s, r, len, lamp);
		else hidden += lamp > 0 ? sphere_cover(q, L.s, r, len, lamp) : shadow_sphere_hit(q, L.s, r, len) ? 1.0f : 0.0f;
	}
	return std::max(1 - hidden, 0.0f) * glass;
}

// The light on a spot of such a mesh, instead of what shade() does for the rest. The polish on top is the same.
TUBE_APART static void scatter_shade(const Vec3& r, const Vec3& ii, ZRay_Object* face, float u, float v, Colour<float>& light, Colour<float>& glow)
{
	const SmoothMesh& M = *g_smooth[face->smooth]; const Material& mat = face->material;
	const Vec3 n = M.inwards(u, v); const SmoothMesh::Spot s = M.spot(u, v);
	const bool shiny = g_option_specular && mat.specular > 0;
	auto blend = [&](const std::vector<Rgb4>& of) { Rgb4 b; for (int k = 0; k < 3; k++) for (int c = 0; c < 4; c++) b.c[c] += of[s.at[k]].c[c] * s.w[k]; return b; };
	for (size_t li = 0; li < g_lights_active.size(); li++) {
		const Light& L = *g_lights_active[li]; const size_t lamp = g_lights_active[li] - g_lights.data(); const auto& S = M.soaked[lamp];
		if ((S.light.empty() && lamp) || M.clear[li] == 2) continue;
		const Vec3 d = ii - L.s; const float len = d.length(), pass = !lamp ? lamp_on(L, ii, n) * (g_option_shadows ? light_visible(g_lights_active[li], li, d, len, face, u, v) : 1.0f) : g_option_shadows && !M.passers[li].empty() ? scatter_pass(M, li, L, d, len) : 1.0f;
		if (pass <= 0) continue;
		const Rgb4 b = lamp ? blend(S.light) : Rgb4{ { 1, 1, 1, 1 } };
		light.r += L.colour.r * b.c[0] * pass; light.g += L.colour.g * b.c[1] * pass; light.b += L.colour.b * b.c[2] * pass;
		if (!shiny) continue;
		const Vec3 h = d * (1 / len) + r; const float nh = n.dot(h);
		if (nh <= 0) continue;
		const float k = mat.specular * ipow(nh / h.length(), mat.shininess);
		if (k < 0.0005f) continue;
		float F = lamp_on(L, ii, n) * k;
		if (F > 0 && g_option_shadows) F *= light_visible(g_lights_active[li], li, d, len, face, u, v);
		glow.r += L.colour.r * F; glow.g += L.colour.g * F; glow.b += L.colour.b * F;
	}
	if (!g_option_ambient) return;
	const float above = 0.5f + 0.5f * n.y, day = !g_ground.on ? 0 : face->indoors ? g_ground.daylight(ii.z) : 1, movers = g_option_ao ? movers_open(face, ii, n * -1) : 1.0f;
	const Rgb4 open = g_option_ao ? blend(M.soaked_open) : Rgb4{ { 1, 1, 1, 1 } };
	float plain = 1; Rgb4 b = { { 0,0,0,0 } };
	if (day < 1 && g_bounce_on && bounced(face, u, v, n, b)) plain = g_bounce_ambient;
	const Colour<float>& lo = g_ambient_below, & hi = g_ambient_above, & dlo = g_day_below, & dhi = g_day_above;
	auto all = [&](float lo, float hi, float dlo, float dhi, int c) { return (1 - day) * movers * (b.c[c] + open.c[c] * plain * (lo + (hi - lo) * above)) + day * movers * open.c[c] * (dlo + (dhi - dlo) * above); };
	light.r += all(lo.r, hi.r, dlo.r, dhi.r, 0); light.g += all(lo.g, hi.g, dlo.g, dhi.g, 1); light.b += all(lo.b, hi.b, dlo.b, dhi.b, 2);
}
