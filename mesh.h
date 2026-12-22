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
struct SmoothMesh
{
	struct Corner { Vec3 at, out; };		// out: the way out of the surface, blended between the faces round it
	std::vector<Corner> corners;
	std::vector<std::array<int, 3>> tris;
	TriangleTree tree;
	Vec3 lo = { 1e30f, 1e30f, 1e30f }, hi = { -1e30f, -1e30f, -1e30f };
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
		// Halve every edge that's too long, until none is. Two triangles agree about the edge they share, so no gaps open.
		for (int pass = 0; pass < 8; pass++) {
			std::map<std::pair<int, int>, int> halves; std::vector<std::array<int, 3>> next; bool any = false;
			auto half = [&](int a, int b) {
				const Vec3 d = corners[a].at - corners[b].at;
				if (d.length() <= biggest) return -1;
				const auto key = std::minmax(a, b); const auto it = halves.find(key);
				if (it != halves.end()) return it->second;
				const Corner &p = corners[key.first], &q = corners[key.second], m = { (p.at + q.at) * 0.5f, (p.out + q.out).unitary() };
				corners.push_back(m);
				return halves[key] = static_cast<int>(corners.size()) - 1;
			};
			for (const auto& t : tris) {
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
			tris.swap(next);
			if (!any) break;
		}
		std::vector<Tri> all;
		for (const auto& t : tris) all.push_back({ corners[t[0]].at, corners[t[1]].at, corners[t[2]].at });
		while (!all.empty() && static_cast<int>(all.size()) <= TRI_LANES) { all.push_back(all.back()); tris.push_back(tris.back()); }		// the tree wants more than one block
		tree.build(all);
		for (const Corner& c : corners) {
			lo = { std::min(lo.x, c.at.x), std::min(lo.y, c.at.y), std::min(lo.z, c.at.z) };
			hi = { std::max(hi.x, c.at.x), std::max(hi.y, c.at.y), std::max(hi.z, c.at.z) };
		}
		open.assign(corners.size(), 1.0f);
	}
	Vec3 middle() const { return (lo + hi) * 0.5f; }
	float radius() const { float r2 = 0; for (const Corner& c : corners) { const Vec3 d = c.at - middle(); r2 = std::max(r2, d.dot(d)); } return std::sqrt(r2) + 0.01f; }

	// How far along r the nearest triangle closer than R is, and which. 0 = none. (Not one closer than a hair: a ray that starts on it.)
	float hit(const Vec3& o, const Vec3& r, float R, float& which) const
	{
		int block = -1;
		const float t = tree.walk<false, true>(o, r, 0.02f, R, &block);
		if (block < 0) return 0;
		which = static_cast<float>(tree.which(block, o, r, t));
		return t;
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
		if (!near_line(o, r, lamp)) return 0;
		const int RAYS = 24;
		const Vec3 p = o + r, way = r * (1 / r_len), a = (std::fabs(way.y) < 0.9f ? Vec3{ 0,1,0 } : Vec3{ 1,0,0 }).cross_product(way).unitary(), b = way.cross_product(a);
		int hidden = 0;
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
	struct Spot { const int* at; float w[3]; };		// three corners, and how much each counts
	Spot spot(float u, float v) const
	{
		const int q = static_cast<int>(v); const float b = (q >> 12) / 4095.0f, c = (q & 4095) / 4095.0f;
		return { tris[static_cast<int>(u)].data(), { std::max(1 - b - c, 0.0f), b, c } };
	}
	Vec3 inwards(float u, float v) const { const Spot s = spot(u, v); return (corners[s.at[0]].out * -s.w[0] - corners[s.at[1]].out * s.w[1] - corners[s.at[2]].out * s.w[2]).unitary(); }
	float openness(float u, float v) const { const Spot s = spot(u, v); return open[s.at[0]] * s.w[0] + open[s.at[1]] * s.w[1] + open[s.at[2]] * s.w[2]; }
	void forget(size_t lamp) { if (lamp < seen.size() && seen[lamp]) for (size_t k = 0; k < corners.size(); k++) seen[lamp][k].store(0, std::memory_order_relaxed); }
};
