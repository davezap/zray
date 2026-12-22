#pragma once
// Smooth meshes: curved shapes made of many small triangles. Included by engine.cpp, after terrain.h, whose tree of boxes
// finds which triangle a ray hits without trying them all.
//
// A flat-sided mesh is made of planes instead (see add_face() in engine.cpp). Here the whole mesh is one object: a ball
// that only marks out where it is, as for a fin.
//
// What changes slowly is worked out at the corners of the triangles, and blended across each: how much of each lamp gets
// there (kept, as neither the mesh nor most lamps move), how open to the room it is, and the light bounced onto it. So
// big triangles are cut up into smaller ones first. The light itself is worked out for every pixel.
struct Rgb4 { float c[4] = { 0,0,0,0 }; };		// r, g, b, spare: four load in one go
struct SmoothMesh
{
	struct Corner { Vec3 at, out; };		// out: the way out of the surface, blended between the faces round it
	std::vector<Corner> corners;
	std::vector<std::array<int, 3>> tris;
	TriangleTree tree;
	Vec3 lo = { 1e30f, 1e30f, 1e30f }, hi = { -1e30f, -1e30f, -1e30f };
	// What it's painted with, for one read from a file (see add_model() in engine.cpp). Without skins it's its object's colour all over.
	struct Skin { Colour<float> colour; std::shared_ptr<Texture> picture; float emit = 0; bool holes = false, sheet = false; float shine = 1; };		// sheet: thin, so you can see its back. shine: how shiny it is, against the mesh's material
	std::vector<Skin> skins;
	std::vector<uint16_t> skin;				// which of them each triangle has
	std::vector<UV> uv;						// per corner: where it is in the picture
	std::vector<float> fine;				// per triangle: how many of the picture's texels to one unit of length
	std::vector<int> back; size_t backs = 0;	// per triangle of a sheet: the one that's its other side, with corners of its own, as other light falls there. It isn't in the tree
	std::vector<int> front;					// and for those other sides, from the first of them on: which triangle in the tree each is the back of
	bool trunk = false;						// a tree: what you push about only bumps into its trunk, not into the box round all of it
	bool holes = false;						// some skin has holes in it
	std::vector<float> open;				// per corner: 1 = open to light from all round
	size_t bounce = 0; bool bounced = false;	// where its corners start in g_bounce_sum
	std::vector<uint8_t> clear;				// per active lamp, this frame: nothing that moves, and no glass ball, can come between it and the mesh; 2 = it's too far off to light the mesh at all
	std::vector<std::unique_ptr<std::atomic<uint8_t>[]>> seen;		// per lamp, per corner: 0 = not worked out yet, else 1 + 254 * how much of the lamp it sees

	// faces: points in order round the edge. Where two faces meet at less than `crease` degrees the edge is smooth.
	void build(const std::vector<Vec3>& points, const std::vector<std::vector<int>>& faces, float crease, float biggest)
	{
		const float same = std::cos(crease * 0.0174533f);
		std::vector<Vec3> n(faces.size()); std::vector<std::vector<int>> round(points.size());
		for (size_t f = 0; f < faces.size(); f++) {
			const auto& F = faces[f];
			n[f] = { 0,0,0 };
			for (size_t k = 1; k + 1 < F.size(); k++) n[f] = n[f] + (points[F[k]] - points[F[0]]).cross_product(points[F[k + 1]] - points[F[0]]);	// as long as twice its area, so big faces count for more
			for (int p : F) round[p].push_back(static_cast<int>(f));
		}
		std::map<std::array<int, 4>, int> made;
		for (size_t f = 0; f < faces.size(); f++) {
			if (n[f].length() < 1e-6f) continue;
			std::vector<int> ids;
			for (int p : faces[f]) {
				const Vec3 mine = n[f].unitary(); Vec3 sum = { 0,0,0 };
				for (int g : round[p]) if (n[g].length() > 1e-6f && n[g].unitary().dot(mine) >= same) sum = sum + n[g];
				sum = sum.unitary();
				const std::array<int, 4> key = { p, static_cast<int>(std::lround(sum.x * 500)), static_cast<int>(std::lround(sum.y * 500)), static_cast<int>(std::lround(sum.z * 500)) };
				const auto it = made.find(key);
				if (it != made.end()) ids.push_back(it->second);
				else { made[key] = static_cast<int>(corners.size()); ids.push_back(static_cast<int>(corners.size())); corners.push_back({ points[p], sum }); }
			}
			for (size_t k = 1; k + 1 < ids.size(); k++) tris.push_back({ ids[0], ids[k], ids[k + 1] });
		}
		finish(biggest);
	}

	// Once corners and tris are filled in (and for a model from a file: uv, skin and skins).
	void finish(float biggest)
	{
		// Halve every edge that's too long, until none is. Two triangles agree about the edge they share, so no gaps open.
		for (int pass = 0; pass < 8; pass++) {
			std::map<std::pair<int, int>, int> halves; std::vector<std::array<int, 3>> next; std::vector<uint16_t> next_skin; bool any = false;
			auto half = [&](int a, int b) {
				const Vec3 d = corners[a].at - corners[b].at;
				if (d.length() <= biggest) return -1;
				const auto key = std::minmax(a, b); const auto it = halves.find(key);
				if (it != halves.end()) return it->second;
				const Corner &p = corners[key.first], &q = corners[key.second], m = { (p.at + q.at) * 0.5f, (p.out + q.out).unitary() };
				corners.push_back(m);
				if (!uv.empty()) { const UV a = uv[key.first], b = uv[key.second]; UV c; c.u = (a.u + b.u) * 0.5f; c.v = (a.v + b.v) * 0.5f; uv.push_back(c); }
				return halves[key] = static_cast<int>(corners.size()) - 1;
			};
			for (size_t n = 0; n < tris.size(); n++) {
				if (!skin.empty()) next_skin.resize(next.size(), n ? skin[n - 1] : 0);
				const auto& t = tris[n];
				const int m[3] = { half(t[0], t[1]), half(t[1], t[2]), half(t[2], t[0]) };
				const int cut = (m[0] >= 0) + (m[1] >= 0) + (m[2] >= 0);
				if (!cut) { next.push_back(t); continue; }
				any = true;
				if (cut == 3) { next.push_back({ t[0], m[0], m[2] }); next.push_back({ m[0], t[1], m[1] }); next.push_back({ m[2], m[1], t[2] }); next.push_back({ m[0], m[1], m[2] }); continue; }
				int k = 0;
				if (cut == 1) { while (m[k] < 0) k++; const int a = t[k], b = t[(k + 1) % 3], c = t[(k + 2) % 3]; next.push_back({ a, m[k], c }); next.push_back({ m[k], b, c }); continue; }
				while (m[k] >= 0) k++;		// k: the edge that isn't cut
				const int a = t[k], b = t[(k + 1) % 3], c = t[(k + 2) % 3], bc = m[(k + 1) % 3], ca = m[(k + 2) % 3];
				next.push_back({ a, b, bc }); next.push_back({ a, bc, ca }); next.push_back({ ca, bc, c });
			}
			if (!skin.empty()) { next_skin.resize(next.size(), skin.back()); skin.swap(next_skin); }
			tris.swap(next);
			if (!any) break;
		}
		std::vector<Tri> all;
		for (const auto& t : tris) all.push_back({ corners[t[0]].at, corners[t[1]].at, corners[t[2]].at });
		while (!all.empty() && static_cast<int>(all.size()) <= TRI_LANES) { all.push_back(all.back()); tris.push_back(tris.back()); if (!skin.empty()) skin.push_back(skin.back()); }		// the tree wants more than one block
		tree.build(all);
		back.clear(); front.clear(); backs = 0;
		if (std::any_of(skins.begin(), skins.end(), [](const Skin& k) { return k.sheet; })) {
			const size_t n = tris.size(); back.assign(n, -1);
			std::vector<int> other(corners.size(), -1);
			for (size_t t = 0; t < n; t++) {
				if (!skins[skin[t]].sheet) continue;
				std::array<int, 3> q = { tris[t][0], tris[t][2], tris[t][1] };
				for (int& k : q) { if (other[k] < 0) { other[k] = static_cast<int>(corners.size()); const Corner was = corners[k]; const UV at = uv[k]; corners.push_back({ was.at, was.out * -1 }); uv.push_back(at); } k = other[k]; }
				back[t] = static_cast<int>(tris.size()); tris.push_back(q); skin.push_back(static_cast<uint16_t>(skin[t])); front.push_back(static_cast<int>(t));
			}
			backs = tris.size() - n;
		}
		for (const Corner& c : corners) {
			lo = { std::min(lo.x, c.at.x), std::min(lo.y, c.at.y), std::min(lo.z, c.at.z) };
			hi = { std::max(hi.x, c.at.x), std::max(hi.y, c.at.y), std::max(hi.z, c.at.z) };
		}
		open.assign(corners.size(), 1.0f);
		holes = false;
		for (const Skin& k : skins) holes |= k.holes;
		if (skins.empty()) return;
		fine.assign(tris.size(), 0.0f);
		for (size_t n = 0; n < tris.size(); n++) if (const Texture* T = skins[skin[n]].picture.get()) {
			const auto& t = tris[n]; const UV a = uv[t[0]], b = uv[t[1]], c = uv[t[2]];
			const float area = Vec3(corners[t[1]].at - corners[t[0]].at).cross_product(corners[t[2]].at - corners[t[0]].at).length(), on = std::fabs((b.u - a.u) * (c.v - a.v) - (c.u - a.u) * (b.v - a.v)) * T->bmWidth * T->bmHeight;
			fine[n] = std::sqrt(on / std::max(area, 1e-12f));
		}
	}
	// Light that soaks into it, if its material lets it: see scatter.h.
	struct Soaked { Vec3 from = { 1e30f, 0, 0 }; int soft = -1; bool shadows = false; std::vector<Rgb4> light; };	// what comes out at each corner, in white light, and for where the lamp was. Empty = none
	std::vector<Soaked> soaked; std::vector<Rgb4> soaked_open;		// per lamp; and of light from all round
	std::shared_ptr<struct ScatterTree> soak;
	std::vector<std::vector<const ZRay_Object*>> passers;			// per active lamp, this frame: what may come between that can move, and glass

	Vec3 middle() const { return (lo + hi) * 0.5f; }
	float radius() const { float r2 = 0; for (const Corner& c : corners) { const Vec3 d = c.at - middle(); r2 = std::max(r2, d.dot(d)); } return std::sqrt(r2) + 0.01f; }

	// Calls f with each triangle whose box, seen from above, comes within `wide` of (x, z), between heights `top` and `bottom`.
	template<class F> void near_spot(float x, float z, float wide, float top, float bottom, F f, int node = 0) const
	{
		if (node < 0) { for (int l = 0; l < TRI_LANES; l++) if (const int t = tree.ids[static_cast<size_t>(~node) * TRI_LANES + l]; t >= 0) f(tris[t]); return; }
		const TreeNode& N = tree.nodes[node];
		for (int s = 0; s < 2; s++) if (N.lo[s][0] <= x + wide && N.hi[s][0] >= x - wide && N.lo[s][2] <= z + wide && N.hi[s][2] >= z - wide && N.lo[s][1] <= bottom && N.hi[s][1] >= top) near_spot(x, z, wide, top, bottom, f, N.kid[s]);
	}

	// How far along r the nearest triangle closer than R is, and which. 0 = none. (Not one closer than a hair: a ray that starts on it.)
	// near_: for a ray from the eye, what its block of the screen could meet (see TriangleTree::gather).
	float hit(const Vec3& o, const Vec3& r, float R, float& which, const TriangleTree::Near* near_ = nullptr) const
	{
		float from = 0.02f;
		for (int tries = 0; tries < 16; tries++) {
			int tri = -1;
			const float t = near_ ? tree.look(*near_, o, r, from, R, &tri) : tree.walk<false, true>(o, r, from, R, &tri);
			if (tri < 0) return 0;
			if (!back.empty() && back[tri] >= 0) {
				const auto& q = tris[tri]; const Vec3 a = corners[q[0]].at;
				if (Vec3(corners[q[1]].at - a).cross_product(corners[q[2]].at - a).dot(r) > 0) tri = back[tri];
			}
			which = static_cast<float>(tri);
			if (!holes || !hole_at(tri, o + r * t)) return t;
			from = t + 0.01f;		// through a hole in it: on to what's behind
		}
		return 0;
	}
	bool hole_at(int tri, const Vec3& p) const
	{
		const Skin& K = skins[skin[tri]];
		if (!K.holes || !K.picture) return false;
		const UV at = uv_at(spot(static_cast<float>(tri), pack(tri, p)));
		return K.picture->get_sized(at.u, at.v, 1).a < 128;
	}
	// Does it touch the line from o to o + r, give or take `wide`? Its box, that is.
	bool near_line(const Vec3& o, const Vec3& r, float wide) const
	{
		float in = 0, out = 1;
		const float O[3] = { o.x, o.y, o.z }, D[3] = { r.x, r.y, r.z }, L[3] = { lo.x - wide, lo.y - wide, lo.z - wide }, H[3] = { hi.x + wide, hi.y + wide, hi.z + wide };
		for (int k = 0; k < 3; k++) {
			if (std::fabs(D[k]) < 1e-12f) { if (O[k] < L[k] || O[k] > H[k]) return false; continue; }
			const float a = (L[k] - O[k]) / D[k], b = (H[k] - O[k]) / D[k];
			in = std::max(in, std::min(a, b)); out = std::min(out, std::max(a, b));
		}
		return in <= out;
	}
	bool blocks(const Vec3& o, const Vec3& r) const { return near_line(o, r, 0) && tree.walk<true>(o, r, 1e-6f, 0.99999f) < 0.99999f; }
	// Share of a lamp of this size at o that it hides from the point o + r. No short cut here: some rays, spread over the lamp.
	float cover(const Vec3& o, const Vec3& r, float r_len, float lamp) const
	{
		// The rays to the lamp spread out from the point, so by the time they reach the mesh they're this wide. (The sun is huge, and far away.)
		const Vec3 m = middle(), h = (hi - lo) * 0.5f; const float reach = Vec3(o + r - m).length() + h.length();
		if (!near_line(o, r, lamp * std::min(1.0f, reach / r_len) * 1.001f + 0.01f)) return 0;
		const int RAYS = 24;
		const Vec3 p = o + r, way = r * (1 / r_len), a = (std::fabs(way.y) < 0.9f ? Vec3{ 0,1,0 } : Vec3{ 1,0,0 }).cross_product(way).unitary(), b = way.cross_product(a);
		int hidden = 0;
#ifdef ZRAY_SIMD
		if (g_use_simd) {
			static const auto turn = [] { std::array<std::array<float, 2>, RAYS> t; for (int k = 0; k < RAYS; k++) { const float q = std::sqrt((k + 0.5f) / RAYS), th = k * 2.399963f; t[k] = { q * std::cos(th), q * std::sin(th) }; } return t; }();
			TriangleTree::Beam B; B.n = RAYS;
			for (int k = 0; k < RAYS; k++) { const Vec3 d = o + a * (lamp * turn[k][0]) + b * (lamp * turn[k][1]) - p; B.x[k] = d.x; B.y[k] = d.y; B.z[k] = d.z; }
			return static_cast<float>(tree.hidden(p, B, 1e-6f)) / RAYS;
		}
#endif
		for (int k = 0; k < RAYS; k++) {
			const float q = lamp * std::sqrt((k + 0.5f) / RAYS), th = k * 2.399963f;
			hidden += tree.walk<true>(p, o + a * (q * std::cos(th)) + b * (q * std::sin(th)) - p, 1e-6f, 1.0f) < 1.0f;
		}
		return static_cast<float>(hidden) / RAYS;
	}

	// Where on its triangle a spot is, packed in one float: the shares of its second and third corners, 12 bits each.
	float pack(int tri, const Vec3& p) const
	{
		const auto& t = tris[tri]; const Vec3 e = corners[t[1]].at - corners[t[0]].at, f = corners[t[2]].at - corners[t[0]].at, d = p - corners[t[0]].at;
		const float ee = e.dot(e), ef = e.dot(f), ff = f.dot(f), de = d.dot(e), df = d.dot(f), k = 1 / std::max(ee * ff - ef * ef, 1e-20f);
		const float b = std::min(std::max((ff * de - ef * df) * k, 0.0f), 1.0f), c = std::min(std::max((ee * df - ef * de) * k, 0.0f), 1 - b);
		return std::floor(b * 4095) * 4096 + std::floor(c * 4095);
	}
	// The same spot on the other side of a sheet. Its triangle goes round the other way, so the second and third corners change places.
	bool other_side(float u, float v, float& u2, float& v2) const
	{
		const int t = static_cast<int>(u), n = static_cast<int>(back.size()), o = t < n ? back[t] : t - n < static_cast<int>(front.size()) ? front[t - n] : -1, q = static_cast<int>(v);
		if (o < 0) return false;
		u2 = static_cast<float>(o); v2 = static_cast<float>((q & 4095) << 12 | q >> 12); return true;
	}
	struct Spot { const int* at; float w[3]; };		// three corners, and how much each counts
	Spot spot(float u, float v) const
	{
		const int q = static_cast<int>(v); const float b = (q >> 12) / 4095.0f, c = (q & 4095) / 4095.0f;
		return { tris[static_cast<int>(u)].data(), { std::max(1 - b - c, 0.0f), b, c } };
	}
	UV uv_at(const Spot& s) const { UV r; for (int k = 0; k < 3; k++) { r.u += uv[s.at[k]].u * s.w[k]; r.v += uv[s.at[k]].v * s.w[k]; } return r; }
	const Skin& skin_of(float u) const { return skins[skin[static_cast<int>(u)]]; }
	// Its picture's colour there. `wide`: how much of the surface a pixel of the screen covers, across.
	Colour<BYTE> texel(float u, float v, float wide) const { const UV at = uv_at(spot(u, v)); return skin_of(u).picture->get_sized(at.u, at.v, wide * fine[static_cast<int>(u)]); }

	// Bounced light on a big mesh: for every corner it would take minutes, and it hardly changes from one to the next. So
	// it's worked out at a few places in the box round the mesh, for light coming from each of the six sides, and blended.
	int across[3] = { 0, 0, 0 }; Vec3 probe0 = { 0,0,0 }, probe_step = { 1,1,1 };		// how many places each way (0: every corner instead)
	void set_probes()
	{
		const float L[3] = { lo.x, lo.y, lo.z }, H[3] = { hi.x, hi.y, hi.z }; float from[3], step[3];
		for (int k = 0; k < 3; k++) {
			const float in = std::min(3.0f, (H[k] - L[k]) / 4), size = H[k] - L[k] - 2 * in;		// a little inside it, so clear of the floor it stands on
			across[k] = std::min(2 + static_cast<int>(size / 80), 6);
			from[k] = L[k] + in; step[k] = std::max(size / (across[k] - 1), 1e-3f);
		}
		probe0 = { from[0], from[1], from[2] }; probe_step = { step[0], step[1], step[2] };
	}
	size_t probes() const { return static_cast<size_t>(across[0]) * across[1] * across[2]; }
	Vec3 probe(size_t n) const { const int x = static_cast<int>(n % across[0]), y = static_cast<int>(n / across[0] % across[1]), z = static_cast<int>(n / across[0] / across[1]); return { probe0.x + x * probe_step.x, probe0.y + y * probe_step.y, probe0.z + z * probe_step.z }; }
	size_t bounce_cells() const { return across[0] ? probes() * 6 : corners.size(); }
	Vec3 inwards(float u, float v) const { const Spot s = spot(u, v); return (corners[s.at[0]].out * -s.w[0] - corners[s.at[1]].out * s.w[1] - corners[s.at[2]].out * s.w[2]).unitary(); }
	float openness(float u, float v) const { const Spot s = spot(u, v); return open[s.at[0]] * s.w[0] + open[s.at[1]] * s.w[1] + open[s.at[2]] * s.w[2]; }
	void forget(size_t lamp) { if (lamp < seen.size() && seen[lamp]) for (size_t k = 0; k < corners.size(); k++) seen[lamp][k].store(0, std::memory_order_relaxed); }
};
