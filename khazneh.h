#pragma once
// The front of the Khazneh, the Treasury at Petra, carved in the cliff round the way in, and broken rocks strewn about.
// Included by terrain.h. All of it's worked out here: there's no model file. Its triangles go in the land's own tree, so
// rays, shadows and the picture of rock all work as they do for the cliff.
struct Carved : RockDice
{
	struct Corner { Vec3 at, out; float open = 1; };		// open: how much of the sky and the land it can see
	struct Stone { float x, z, r; };			// what stops you, or a ball
	std::vector<Corner> corners; std::vector<std::array<int, 3>> tris;
	std::vector<Stone> stones; std::vector<std::array<float, 4>> walls;		// walls: x0, z0, x1, z1
	TriangleTree solid;							// for walking into: just these triangles
	int first = 0;								// where they start among the land's

	// Laying out the front: u to the right, h up from the ground, d forward from its back wall.
	float mid = 500, level = 100, back = -3401;
	Vec3 P(float u, float h, float d) const { return { mid + u, level - h, back - d }; }
	static Vec3 D(float u, float h, float d) { return { u, -h, -d }; }
	static constexpr float FINE = 46;			// no edge of the front is much longer than this, or the shading in its corners would smear

	int put(const Vec3& at, const Vec3& out) { corners.push_back({ at, out }); return static_cast<int>(corners.size()) - 1; }
	// nu x nv patches of f(s, t), s and t from 0 to 1. smooth: rounded, else each patch is flat. out(s, t): roughly the way out.
	template <class F, class O> void sheet(int nu, int nv, bool smooth, F f, O out)
	{
		auto at = [&](int i, int j) { return f(static_cast<float>(i) / nu, static_cast<float>(j) / nv); };
		auto facing = [&](Vec3 n, float s, float t) { const float l = n.length(); n = l > 1e-9f ? n * (1 / l) : out(s, t); return n.dot(out(s, t)) < 0 ? n * -1 : n; };
		if (smooth) {
			const int base = static_cast<int>(corners.size()); const float e = 0.004f;
			for (int j = 0; j <= nv; j++) for (int i = 0; i <= nu; i++) {
				const float s = static_cast<float>(i) / nu, t = static_cast<float>(j) / nv;
				put(f(s, t), facing(Vec3(f(s + e, t) - f(s - e, t)).cross_product(f(s, std::min(t + e, 1.0f)) - f(s, std::max(t - e, 0.0f))), s, t));
			}
			for (int j = 0; j < nv; j++) for (int i = 0; i < nu; i++) { const int a = base + j * (nu + 1) + i, b = a + 1, c = a + nu + 1, d = c + 1; tris.push_back({ a, b, c }); tris.push_back({ d, c, b }); }
			return;
		}
		for (int j = 0; j < nv; j++) for (int i = 0; i < nu; i++) {
			const Vec3 a = at(i, j), b = at(i + 1, j), c = at(i, j + 1), d = at(i + 1, j + 1), n = facing(Vec3(d - a).cross_product(c - b), (i + 0.5f) / nu, (j + 0.5f) / nv);
			const int k = put(a, n); put(b, n); put(c, n); put(d, n); tris.push_back({ k, k + 1, k + 2 }); tris.push_back({ k + 3, k + 2, k + 1 });
		}
	}
	static int cuts(float len) { return std::max(1, static_cast<int>(std::ceil(len / FINE))); }
	void quad(const Vec3& a, const Vec3& b, const Vec3& c, const Vec3& d, const Vec3& out)		// a b along the bottom, c d along the top
	{
		sheet(cuts(std::max(Vec3(b - a).length(), Vec3(d - c).length())), cuts(std::max(Vec3(c - a).length(), Vec3(d - b).length())), false, [&](float s, float t) { return (a * (1 - s) + b * s) * (1 - t) + (c * (1 - s) + d * s) * t; }, [&](float, float) { return out; });
	}
	using Line = std::vector<std::array<float, 2>>;
	// A moulding: `shape` (how far out, how high; going up) carried along `plan` (u, d), with the outside on its left as d grows.
	void mould(const Line& plan, const Line& shape)
	{
		const size_t n = plan.size(); std::vector<std::array<float, 2>> side, miter(n);
		for (size_t k = 0; k + 1 < n; k++) { const float du = plan[k + 1][0] - plan[k][0], dd = plan[k + 1][1] - plan[k][1], l = std::sqrt(du * du + dd * dd); side.push_back({ -dd / l, du / l }); }
		for (size_t k = 0; k < n; k++) { const auto& a = side[k ? k - 1 : 0], & b = side[std::min(k, n - 2)]; const float q = 1 / (1 + a[0] * b[0] + a[1] * b[1]); miter[k] = { (a[0] + b[0]) * q, (a[1] + b[1]) * q }; }
		auto at = [&](size_t k, const std::array<float, 2>& s) { return P(plan[k][0] + miter[k][0] * s[0], s[1], plan[k][1] + miter[k][1] * s[0]); };
		for (size_t k = 0; k + 1 < n; k++) for (size_t q = 0; q + 1 < shape.size(); q++) {
			const float o = shape[q + 1][0] - shape[q][0], up = shape[q + 1][1] - shape[q][1];
			quad(at(k, shape[q]), at(k + 1, shape[q]), at(k, shape[q + 1]), at(k + 1, shape[q + 1]), D(side[k][0] * up, -o, side[k][1] * up));
		}
	}
	void box(float u0, float u1, float d0, float d1, float h0, float h1)
	{
		mould({ { u0, d0 }, { u0, d1 }, { u1, d1 }, { u1, d0 } }, { { 0, h0 }, { 0, h1 } });
		quad(P(u0, h1, d0), P(u1, h1, d0), P(u0, h1, d1), P(u1, h1, d1), D(0, 1, 0));
		if (h0 > 0) quad(P(u0, h0, d0), P(u1, h0, d0), P(u0, h0, d1), P(u1, h0, d1), D(0, -1, 0));
	}
	// Something turned on a lathe: shape is how wide, how high. leaf(turn, h): multiplies how wide it is.
	template <class L> void turned(float u, float d, const Line& shape, int sides, L leaf)
	{
		for (size_t q = 0; q + 1 < shape.size(); q++) {
			const float r0 = shape[q][0], r1 = shape[q + 1][0], h0 = shape[q][1], h1 = shape[q + 1][1];
			sheet(sides, std::max(1, static_cast<int>((h1 - h0) / 60)), true, [&](float s, float t) { const float a = s * 6.2831853f, h = h0 + (h1 - h0) * t, r = (r0 + (r1 - r0) * t) * leaf(a, h); return P(u + r * std::sin(a), h, d + r * std::cos(a)); },
				[&](float s, float) { const float a = s * 6.2831853f, up = h1 - h0, o = r1 - r0; return D(std::sin(a) * (up + 0.01f), -o, std::cos(a) * (up + 0.01f)); });
		}
	}
	void turned(float u, float d, const Line& shape, int sides = 20) { turned(u, d, shape, sides, [](float, float) { return 1.0f; }); }
	void lump(float u, float h, float d, float a, float b, float c)		// an egg, a wide, b high, c deep
	{
		sheet(12, 8, true, [&](float s, float t) { const float q = s * 6.2831853f, v = (t - 0.5f) * 3.14159f; return P(u + a * std::cos(v) * std::sin(q), h + b * std::sin(v), d + c * std::cos(v) * std::cos(q)); },
			[&](float s, float t) { const float q = s * 6.2831853f, v = (t - 0.5f) * 3.14159f; return D(std::cos(v) * std::sin(q), std::sin(v), std::cos(v) * std::cos(q)); });
	}
	void column(float u, float d, float h0, float h1, float r)
	{
		const float b = r * 1.1f, cap = r * 2.5f, H = h1 - cap;
		box(u - r * 1.45f, u + r * 1.45f, d - r * 1.45f, d + r * 1.45f, h0, h0 + b * 0.4f);
		turned(u, d, { { r * 1.4f, h0 + b * 0.4f }, { r * 1.42f, h0 + b * 0.62f }, { r * 1.15f, h0 + b * 0.75f }, { r * 1.15f, h0 + b * 0.88f }, { r * 1.26f, h0 + b * 1.0f }, { r * 1.24f, h0 + b * 1.12f }, { r, h0 + b * 1.25f } });
		turned(u, d, { { r, h0 + b * 1.25f }, { r * 0.98f, h0 + (H - h0) * 0.4f }, { r * 0.86f, H - r * 0.2f } });
		turned(u, d, { { r * 0.86f, H - r * 0.2f }, { r * 0.98f, H - r * 0.12f }, { r * 0.98f, H }, { r * 0.86f, H } });
		// Its capital: a bell in two rows of leaves that curl over at the top, scrolls at the corners, and a slab.
		auto leaves = [&](float a, float h) { const float t = (h - H) / cap, row = t < 0.42f ? t / 0.42f : t < 0.78f ? (t - 0.42f) / 0.36f : 0; return 1 + (0.05f + 0.30f * row * row) * (0.5f + 0.5f * std::cos(8 * a + (t < 0.42f ? 0.0f : 3.14159f))); };
		sheet(40, 14, true, [&](float s, float t) { const float a = s * 6.2831853f, h = H + cap * 0.86f * t, w = r * (0.88f + 0.10f * t + 0.36f * t * t * t) * leaves(a, h); return P(u + w * std::sin(a), h, d + w * std::cos(a)); }, [&](float s, float) { return D(std::sin(s * 6.2831853f), -0.2f, std::cos(s * 6.2831853f)); });
		for (float a : { -1.0f, 1.0f }) for (float c : { -1.0f, 1.0f }) lump(u + a * r * 1.08f, H + cap * 0.76f, d + c * r * 1.08f, r * 0.24f, r * 0.27f, r * 0.24f);
		box(u - r * 1.32f, u + r * 1.32f, d - r * 1.32f, d + r * 1.32f, H + cap * 0.86f, h1);
	}
	// Beam, frieze and cornice, h0 to h1, round this plan. Little blocks under the cornice where it faces front.
	void beam(const Line& plan, float h0, float h1)
	{
		const float H = h1 - h0; auto y = [&](float t) { return h0 + H * t; };
		mould(plan, { { -30, h0 }, { 0, h0 }, { 0, y(0.16f) }, { H * 0.03f, y(0.16f) }, { H * 0.03f, y(0.34f) }, { H * 0.09f, y(0.38f) }, { H * 0.09f, y(0.42f) }, { 0, y(0.42f) }, { 0, y(0.72f) }, { H * 0.07f, y(0.76f) }, { H * 0.07f, y(0.84f) }, { H * 0.24f, y(0.86f) }, { H * 0.24f, y(0.93f) }, { H * 0.33f, h1 }, { -30, h1 } });
		for (size_t k = 0; k + 1 < plan.size(); k++) if (plan[k][1] == plan[k + 1][1]) {
			const float a = plan[k][0], b = plan[k + 1][0], d = plan[k][1]; const int n = std::max(1, static_cast<int>((b - a) / (H * 0.17f)));
			for (int i = 0; i < n; i++) { const float u = a + (b - a) * (i + 0.5f) / n; box(u - H * 0.045f, u + H * 0.045f, d, d + H * 0.15f, y(0.775f), y(0.85f)); }
		}
	}
	// One slope of a gable: from (u0, h0) up to (u1, h1), with its flat face at d and the moulding along its top.
	void slope(float u0, float h0, float u1, float h1, float d, float thick, float behind)
	{
		const Line s = { { d, 0 }, { d + thick * 0.35f, thick * 0.12f }, { d + thick * 0.35f, thick * 0.4f }, { d + thick * 0.9f, thick * 0.5f }, { d + thick * 0.9f, thick * 0.75f }, { d + thick * 1.15f, thick }, { behind, thick } };
		for (size_t q = 0; q + 1 < s.size(); q++) quad(P(u0, h0 + s[q][1], s[q][0]), P(u1, h1 + s[q][1], s[q][0]), P(u0, h0 + s[q + 1][1], s[q + 1][0]), P(u1, h1 + s[q + 1][1], s[q + 1][0]), D(0, s[q][0] - s[q + 1][0], s[q + 1][1] - s[q][1]));
		quad(P(u0, h0, d), P(u1, h0, d), P(u0, h0, d), P(u1, h1, d), D(0, 0, 1));
	}
	void figure(float u, float h, float d, float size, float lean)		// worn away, as they are now: a robe, a body, a head, an arm raised
	{
		sheet(14, 5, true, [&](float s, float t) { const float a = s * 6.2831853f, r = size * (0.19f - 0.07f * t) * (1 + 0.08f * std::cos(7 * a)); return P(u + r * std::sin(a), h + size * 0.55f * t, d + r * 0.7f * std::cos(a)); }, [](float s, float) { return D(std::sin(s * 6.2831853f), 0.1f, std::cos(s * 6.2831853f)); });
		lump(u + lean * size * 0.02f, h + size * 0.64f, d, size * 0.155f, size * 0.17f, size * 0.11f); lump(u + lean * size * 0.04f, h + size * 0.88f, d + size * 0.02f, size * 0.07f, size * 0.095f, size * 0.075f);
		lump(u + lean * size * 0.19f, h + size * 0.72f, d, size * 0.055f, size * 0.17f, size * 0.06f); lump(u - lean * size * 0.17f, h + size * 0.55f, d, size * 0.05f, size * 0.17f, size * 0.06f);
	}

	void front()
	{
		// ---- The lower storey: a porch with four columns, solid to each side, and a column at each end
		const float W = 335, IN = 210, BEAM = 372, TOP = 462, F = 150;
		quad(P(-W, 0, 0), P(-100, 0, 0), P(-W, TOP, 0), P(-100, TOP, 0), D(0, 0, 1)); quad(P(100, 0, 0), P(W, 0, 0), P(100, TOP, 0), P(W, TOP, 0), D(0, 0, 1)); quad(P(-100, 200, 0), P(100, 200, 0), P(-100, TOP, 0), P(100, TOP, 0), D(0, 0, 1));
		// the doorway's frame, and a gable over it. Its inside is flush with the tunnel's walls and reaches back just behind them: any gap between the two shows the sky
		const float E = 100.02f, INTO = -3;
		for (float s : { -1.0f, 1.0f }) { box(s < 0 ? -136.0f : E, s < 0 ? -E : 136.0f, INTO, 12, 0, 236); box(s < 0 ? -124.0f : E, s < 0 ? -E : 124.0f, 12, 20, 0, 224); }
		box(-E, E, INTO, 12, 200.02f, 236); box(-E, E, 12, 20, 200.02f, 224); mould({ { -136, 0 }, { -136, 12 }, { 136, 12 }, { 136, 0 } }, { { 0, 236 }, { 4, 240 }, { 4, 256 }, { 18, 262 }, { 22, 272 }, { -12, 272 } });
		for (float s : { -1.0f, 1.0f }) {
			const float a = s < 0 ? -W : IN, b = s < 0 ? -IN : W;
			box(a, b, 0, 112, 0, BEAM);
			const float c = (a + b) / 2; box(c - 52, c + 52, 112, 118, 0, 42);		// a plinth, with a rider standing by his horse on it
			figure(c - s * 8, 44, 116, 190, -s); lump(c + s * 14, 128, 114, 46, 27, 16); lump(c + s * 48, 160, 115, 13, 36, 12); lump(c + s * 56, 190, 117, 20, 11, 10); for (float q : { -18.0f, 6.0f, 34.0f }) lump(c + s * q, 78, 114, 6, 38, 8);
			mould({ { a, 0 }, { a, 112 }, { b, 112 }, { b, 0 } }, { { 0, 330 }, { 5, 334 }, { 5, 344 }, { 0, 348 } });
		}
		quad(P(-IN, BEAM, 0), P(IN, BEAM, 0), P(-IN, BEAM, F - 28), P(IN, BEAM, F - 28), D(0, -1, 0));		// the porch's ceiling
		for (float s : { -1.0f, 1.0f }) for (float u : { 118.0f, 205.0f, 306.0f }) { column(s * u, F, 0, BEAM, 23); stones.push_back({ mid + s * u, back - F, 34 }); }
		beam({ { -W, 0 }, { -W, F + 22 }, { W, F + 22 }, { W, 0 } }, BEAM, TOP);
		for (int k = -7; k <= 7; k++) { const float u = k * 44.0f, h = BEAM + 90 * 0.57f; if (k & 1) { lump(u, h, F + 23, 7, 12, 5); lump(u, h - 11, F + 23, 5, 3, 4); } else { lump(u - 12, h + 1, F + 23, 12, 5, 4); lump(u + 12, h + 1, F + 23, 12, 5, 4); lump(u, h, F + 24, 5, 9, 5); } }		// vases, and beasts with wings
		// ---- the low gable over the middle four, and the attic behind it
		const float A = 246, RISE = 78; quad(P(-W - 20, TOP, 0), P(W + 20, TOP, 0), P(-W - 20, TOP, F + 40), P(W + 20, TOP, F + 40), D(0, 1, 0));
		slope(-A, TOP, 0, TOP + RISE, F + 16, 20, 118); slope(A, TOP, 0, TOP + RISE, F + 16, 20, 118);
		turned(0, F + 20, { { 0.1f, TOP + 12 }, { 15, TOP + 14 }, { 17, TOP + 26 }, { 9, TOP + 38 }, { 0.1f, TOP + 40 } }); lump(-26, TOP + 30, F + 17, 20, 7, 5); lump(26, TOP + 30, F + 17, 20, 7, 5);		// a disc between horns
		turned(0, F, { { 16, TOP + RISE + 14 }, { 11, TOP + RISE + 24 }, { 15, TOP + RISE + 38 }, { 7, TOP + RISE + 50 }, { 0.1f, TOP + RISE + 60 } });
		const float LOFT = 586; box(-W, W, 0, 118, TOP, LOFT - 24);
		mould({ { -W, 0 }, { -W, 118 }, { W, 118 }, { W, 0 } }, { { 0, LOFT - 24 }, { 5, LOFT - 21 }, { 5, LOFT - 14 }, { 16, LOFT - 9 }, { 18, LOFT }, { -40, LOFT } }); quad(P(-W, LOFT, 0), P(W, LOFT, 0), P(-W, LOFT, 118), P(W, LOFT, 118), D(0, 1, 0));
		for (float s : { -1.0f, 1.0f }) { lump(s * 296, TOP + 26, 142, 26, 22, 15); lump(s * 316, TOP + 46, 144, 13, 15, 13); }		// lions
		// ---- The upper storey: a round temple in the middle, and half a gable to each side
		const float B2 = 792, T2 = 850;
		quad(P(-W, LOFT, 0), P(W, LOFT, 0), P(-W, 1010, 0), P(W, 1010, 0), D(0, 0, 1));
		turned(0, 34, { { 96, LOFT }, { 96, LOFT + 14 }, { 58, LOFT + 14 }, { 58, B2 } }, 32); figure(0, LOFT + 26, 90, 158, 1);
		for (float a : { -1.45f, -0.72f, 0.72f, 1.45f }) column(80 * std::sin(a), 34 + 80 * std::cos(a), LOFT + 14, B2, 14.5f);
		{ const float H = T2 - B2; auto y = [&](float t) { return B2 + H * t; }; turned(0, 34, { { 50, B2 }, { 95, B2 }, { 95, y(0.18f) }, { 97, y(0.2f) }, { 97, y(0.38f) }, { 101, y(0.42f) }, { 95, y(0.46f) }, { 95, y(0.72f) }, { 101, y(0.78f) }, { 112, y(0.88f) }, { 116, T2 }, { 108, T2 + 1 } }, 40); }
		{ Line roof; for (int k = 0; k <= 10; k++) { const float t = k / 10.0f; roof.push_back({ 108 * std::pow(1 - t, 1.35f) + 15 * t, T2 + 1 + 76 * t }); } turned(0, 34, roof, 40); }
		turned(0, 34, { { 15, 927 }, { 13, 932 }, { 15, 940 }, { 26, 952 }, { 27, 956 } }, 24, [](float a, float h) { return 1 + 0.12f * (h - 927) / 29 * std::cos(8 * a); });
		turned(0, 34, { { 27, 956 }, { 12, 957 }, { 9, 964 }, { 14, 969 }, { 27, 984 }, { 31, 998 }, { 27, 1012 }, { 13, 1022 }, { 12, 1028 }, { 17, 1031 }, { 8, 1036 }, { 0.1f, 1044 } }, 24);		// and the urn, which people shot at for its treasure
		for (float s : { -1.0f, 1.0f }) {
			const float a = s < 0 ? -W : 168, b = s < 0 ? -168 : W; box(a, b, 0, 62, LOFT, B2);
			for (float u : { 186.0f, 317.0f }) column(s * u, 90, LOFT, B2, 16);
			box(s * 251 - 34, s * 251 + 34, 62, 68, LOFT, LOFT + 26); figure(s * 251, LOFT + 26, 70, 150, s);
			beam({ { a, 0 }, { a, 108 }, { b, 108 }, { b, 0 } }, B2, T2); quad(P(a, T2, 0), P(b, T2, 0), P(a, T2, 126), P(b, T2, 126), D(0, 1, 0));
			slope(s * (W + 14), T2, s * 158, T2 + 62, 104, 16, 20); quad(P(s * 158, T2, 20), P(s * 158, T2, 122), P(s * 158, T2 + 78, 20), P(s * 158, T2 + 78, 122), D(-s, 0, 0));		// broken off towards the middle
			box(s * 196 - 20, s * 196 + 20, 0, 58, T2 + 30, 1010); box(s * 300 - 18, s * 300 + 18, 0, 52, T2, 1010);		// the stumps of the obelisks, up into the rock
		}
		auto wall = [&](float u0, float d0, float u1, float d1) { walls.push_back({ mid + u0, back - d0, mid + u1, back - d1 }); };
		for (float s : { -1.0f, 1.0f }) { wall(s * 100, 0, s * IN, 0); wall(s * IN, 0, s * IN, 118); wall(s * IN, 118, s * W, 118); wall(s * W, 118, s * W, 0); wall(s * W, 0, s * 420, 0); }
	}

	// A broken rock: a ball with flat pieces knocked off it, sitting in the sand.
	void rock(float x, float y, float z, float r, unsigned seed)
	{
		auto R = [&](int k) { return dice(k, 77, seed) * 2 - 1; };
		std::vector<Vec3> flat; std::vector<float> far_; for (int k = 0; k < 13; k++) { flat.push_back(Vec3{ R(k * 4) + 0.01f, R(k * 4 + 1) * 0.9f, R(k * 4 + 2) }.unitary()); far_.push_back(0.52f + 0.3f * dice(k, 78, seed)); }
		const Vec3 wide = { 1 + 0.35f * R(90), 0.62f + 0.22f * R(91), 0.9f + 0.3f * R(92) }; const float turn = R(93) * 3.14159f, c = std::cos(turn), s = std::sin(turn), sink = r * 0.22f;
		auto shape = [&](const Vec3& d) {
			float t = 1; for (size_t k = 0; k < flat.size(); k++) if (const float q = d.dot(flat[k]); q > 0.01f) t = std::min(t, far_[k] / q);
			const Vec3 p = { d.x * t * wide.x * r, d.y * t * wide.y * r, d.z * t * wide.z * r }; return Vec3{ x + p.x * c - p.z * s, y + p.y - r * wide.y * 0.62f + sink, z + p.x * s + p.z * c };
		};
		const int n = r > 60 ? 13 : r > 22 ? 8 : r > 9 ? 4 : 3;		// each face of a cube, blown up into a ball
		for (int f = 0; f < 6; f++) {
			auto dir = [&](float a, float b) { a = a * 2 - 1; b = b * 2 - 1; const float o = f & 1 ? -1.0f : 1.0f; return (f < 2 ? Vec3{ o, a, b } : f < 4 ? Vec3{ a, o, b } : Vec3{ a, b, o }).unitary(); };
			sheet(n, n, true, [&](float a, float b) { return shape(dir(a, b)); }, [&](float a, float b) { const Vec3 d = dir(a, b); return Vec3{ d.x * c - d.z * s, d.y, d.x * s + d.z * c }; });
		}
		if (r > 14) stones.push_back({ x, z, r * 0.72f });
	}
	// free(x, z, r): is there room? foot(x): how far forward the cliff comes. ground(x, z): its height.
	template <class Free, class Foot, class Land> void strew(int many, Free free, Foot foot, Land ground)
	{
		for (int k = 0, tries = 0; k < many && tries < many * 20; tries++) {
			auto R = [&](int q) { return dice(tries, q, 900); };
			const bool fallen = R(0) < 0.55f; const float x = mid + (fallen ? (R(1) - 0.5f) * 5600 : (R(1) - 0.5f) * 3600), away = fallen ? 20 + 420 * R(2) * R(2) : 150 + 2300 * R(2);		// most lie where they fell
			const float u = R(3), r = 3.5f + (fallen ? 34 : 15) * u * u * u + (R(4) < (fallen ? 0.12f : 0.03f) ? 50 + 75 * R(5) * (fallen ? 1 : 0.4f) : 0), z = foot(x) - away - r * 0.5f;
			if (!free(x, z, r)) continue;
			rock(x, ground(x, z), z, r, 1000 + tries); k++;
			if (r > 40) for (int q = 0; q < 7; q++) { const float a = dice(tries, q, 901) * 6.28f, s = r * (0.75f + 0.8f * dice(tries, q, 902)), e = r * (0.05f + 0.16f * dice(tries, q, 903)), px = x + s * std::cos(a), pz = z + s * std::sin(a); if (pz < foot(px) && free(px, pz, e)) rock(px, ground(px, pz), pz, e, 5000 + tries * 8 + q); }		// chips round the big ones
		}
	}
	void add_to(std::vector<Tri>& all)
	{
		first = static_cast<int>(all.size()); std::vector<Tri> mine;
		for (const auto& t : tris) mine.push_back({ corners[t[0]].at, corners[t[1]].at, corners[t[2]].at });
		all.insert(all.end(), mine.begin(), mine.end()); if (!mine.empty()) solid.build(mine);
	}
	template <class F> void near_spot(float x, float z, float wide, float top, float bottom, F f, int node = 0) const
	{
		if (tris.empty()) return;
		if (node < 0) { for (int l = 0; l < TRI_LANES; l++) if (const int t = solid.ids[static_cast<size_t>(~node) * TRI_LANES + l]; t >= 0) f(tris[t]); return; }
		const TreeNode& N = solid.nodes[node];
		for (int s = 0; s < 2; s++) if (N.lo[s][0] <= x + wide && N.hi[s][0] >= x - wide && N.lo[s][2] <= z + wide && N.hi[s][2] >= z - wide && N.lo[s][1] <= bottom && N.hi[s][1] >= top) near_spot(x, z, wide, top, bottom, f, N.kid[s]);
	}
};
