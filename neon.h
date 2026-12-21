#pragma once
// Neon signs: "zRay" (or any words, in capitals, with arrows) in bent glass tubes, held off a wall on posts.
//
// The tubes are round and really stand in front of the wall, but they aren't in the list of objects, so rays that go
// nowhere near the sign cost the same as before. Instead, the wall looks after them: a ray that reaches the wall works out
// which way it came, and whether a tube was in the way over the last few units. Mirrors and the polished floor get that for
// nothing, because their rays end at the wall in the same way. It's all made at the start from a list of lines.

#include <algorithm>
#include <cmath>
#include <vector>
#include <string>

#include "z_types.h"

struct NeonSign
{
	// The drawing is in its own units: the lettering is about 100 wide and 45 high, with y downwards and z out of the wall.
	float LEFT = -14, TOP = -12, WIDE = 128, HIGH = 74;	// the part of the wall it lights up
	float bx0 = 5, bx1 = 96, by0 = 7, by1 = 44;			// where the tubes are
	std::string text;	// empty: the zRay sign. Otherwise these words: capitals, spaces, < > for arrows, | to change colour
	int ink = 0, ink2 = 0;		// the words' colour, and after a | in them
	static constexpr float THICK = 0.7f, OUT = 4.5f;						// radius of the glass, and how far out its middle is
	enum { BLUE, PINK, AMBER, GREEN, RED, POST };
	struct Tube { Vec3 a, b; int colour; };
	std::vector<Tube> tubes;

	// Light on the wall behind, multiplied by the wall's own colour, so the stone shows up in it.
	struct Halo { float c[3] = {}; };		// r, g, b
	int W = 0, H = 0; std::vector<Halo> halo;

	// Which tubes are within NEAR of each small square of the wall.
	static constexpr float CELL = 2, NEAR_ = 6;
	int cw = 0, ch = 0; std::vector<std::vector<uint8_t>> cells;

	// The shadow each lamp throws on the wall: 255 = dark. Worked out once, as neither the lamps nor the tubes move.
	int sw = 0, sh = 0; std::vector<std::vector<uint8_t>> shade;	// [lamp], empty for the ones that don't need it

	float u0 = 0, v0 = 0, du = 1, dv = 1;	// the lit part of the wall, in the wall's own u, v
	float scale = 1;						// drawing units per unit of world

	static const float* colour(int c)
	{
		static const float C[5][3] = { { 0.02f, 0.6f, 1.0f }, { 1.0f, 0.08f, 0.55f }, { 1.0f, 0.6f, 0.1f }, { 0.1f, 1.0f, 0.3f }, { 1.0f, 0.05f, 0.02f } };
		return C[c];
	}

	// Words: each letter a few straight strokes, 30 high (the zRay lettering is about 37), on posts.
	void letter_strokes()
	{
		struct P { float x, y; };
		// Strokes in a box 10 wide (16 for an arrow) and 14 high, y down; then how far on to the next letter.
		auto glyph = [](char c, std::vector<std::vector<P>>& s) -> float {
			switch (c) {
			case 'A': s = { { {0,14},{5,0},{10,14} }, { {2,9},{8,9} } }; return 10;
			case 'E': s = { { {8,0},{0,0},{0,14},{8,14} }, { {0,7},{6,7} } }; return 8;
			case 'G': s = { { {9,2.5f},{7,0},{3,0},{0,3},{0,11},{3,14},{7,14},{9,12},{9,8},{5.5f,8} } }; return 9;
			case 'I': s = { { {0,0},{0,14} } }; return 0;
			case 'L': s = { { {0,0},{0,14},{8,14} } }; return 8;
			case 'R': s = { { {0,14},{0,0},{6,0},{8.5f,2},{8.5f,5},{6,7},{0,7} }, { {4,7},{9,14} } }; return 9;
			case 'T': s = { { {0,0},{10,0} }, { {5,0},{5,14} } }; return 10;
			case 'X': s = { { {0,0},{9,14} }, { {9,0},{0,14} } }; return 9;
			case 'Y': s = { { {0,0},{5,7},{10,0} }, { {5,7},{5,14} } }; return 10;
			case '<': s = { { {16,7},{0,7} }, { {6,1},{0,7},{6,13} } }; return 16;
			case '>': s = { { {0,7},{16,7} }, { {10,1},{16,7},{10,13} } }; return 16;
			default: s.clear(); return 6;		// a space
			}
		};
		const float k = 12.0f / 14;		// letters 12 high: the glass is as thick as the zRay sign's, for their size
		float x = 0;
		int now = ink;
		for (char c : text) {
			if (c == '|') { now = ink2; continue; }
			std::vector<std::vector<P>> s;
			const float w = glyph(c, s);
			for (auto& stroke : s) {
				for (size_t i = 0; i + 1 < stroke.size(); i++) tubes.push_back({ { (x + stroke[i].x) * k, stroke[i].y * k, OUT }, { (x + stroke[i + 1].x) * k, stroke[i + 1].y * k, OUT }, now });
				tubes.push_back({ { (x + stroke[0].x) * k, stroke[0].y * k, 0 }, { (x + stroke[0].x) * k, stroke[0].y * k, OUT - THICK }, POST });
			}
			x += w + 5;
		}
	}

	void bend()
	{
		const float PI = 3.14159265f;
		tubes.clear();
		if (!text.empty()) {
			letter_strokes();
			bx0 = by0 = 1e9f; bx1 = by1 = -1e9f;
			for (const Tube& q : tubes) for (const Vec3& p : { q.a, q.b }) { bx0 = std::min(bx0, p.x); bx1 = std::max(bx1, p.x); by0 = std::min(by0, p.y); by1 = std::max(by1, p.y); }
			LEFT = bx0 - 8; TOP = by0 - 8; WIDE = bx1 - bx0 + 16; HIGH = by1 - by0 + 16;
			return;
		}
		auto line = [&](int c, float x0, float y0, float x1, float y1) { tubes.push_back({ { x0, y0, OUT }, { x1, y1, OUT }, c }); };
		auto path = [&](int c, std::initializer_list<UV> p) { for (auto a = p.begin(), b = a + 1; b != p.end(); a++, b++) line(c, a->u, a->v, b->u, b->v); };
		auto arc = [&](int c, float x, float y, float r, float from, float to, int N) {
			for (int k = 0; k < N; k++) {
				const float a = (from + (to - from) * k / N) * PI / 180, b = (from + (to - from) * (k + 1) / N) * PI / 180;
				line(c, x + r * std::cos(a), y + r * std::sin(a), x + r * std::cos(b), y + r * std::sin(b));
			}
		};
		auto post = [&](float x, float y) { tubes.push_back({ { x, y, 0 }, { x, y, OUT - THICK }, POST }); };
		path(BLUE, { { 5, 7 }, { 27, 7 }, { 6, 44 }, { 96, 44 } });				// z, its foot shooting off as a ray of light
		post(5, 7); post(50, 44); post(96, 44);
		path(PINK, { { 35, 34 }, { 35, 10 }, { 42, 10 } });						// R
		arc(PINK, 42, 16, 6, -90, 90, 12);
		path(PINK, { { 42, 22 }, { 35, 22 } }); path(PINK, { { 41, 22 }, { 49, 34 } });
		post(35, 34); post(49, 34);
		arc(PINK, 59, 27, 7, 0, 360, 24); path(PINK, { { 66, 19.5f }, { 66, 34 } });		// a
		post(66, 34); post(52, 27);
		path(PINK, { { 72, 19.5f }, { 78.5f, 32 } }); path(PINK, { { 85, 19.5f }, { 75, 39 } });	// y
		post(72, 19.5f); post(85, 19.5f); post(75, 39);
		for (int k = 0; k < 8; k++) {											// a spark, on one post
			const float a = k * PI / 4, in = 0.2f, out = k & 1 ? 5.0f : 7.0f;
			line(AMBER, 93 + in * std::cos(a), 11 + in * std::sin(a), 93 + out * std::cos(a), 11 + out * std::sin(a));
		}
		post(93, 11);
	}

	static float flat_distance2(const Tube& t, float x, float y)
	{
		const float dx = t.b.x - t.a.x, dy = t.b.y - t.a.y, l2 = dx * dx + dy * dy;
		const float s = l2 > 0 ? std::min(std::max(((x - t.a.x) * dx + (y - t.a.y) * dy) / l2, 0.0f), 1.0f) : 0;
		const float ex = x - t.a.x - dx * s, ey = y - t.a.y - dy * s;
		return ex * ex + ey * ey;
	}

	// Hang it on a wall, with the middle at u, v and the lit part `width` units of world across.
	void hang(const ZRay_Object& wall, float u, float v, float width)
	{
		bend();
		du = width / wall.dA_len; dv = width * HIGH / WIDE / wall.dB_len;
		u0 = u - du / 2; v0 = v - dv / 2;
		scale = WIDE / width;

		W = 512; H = static_cast<int>(W * HIGH / WIDE);
		halo.assign(static_cast<size_t>(W) * H, Halo());
		for (int j = 0; j < H; j++) for (int i = 0; i < W; i++) {
			const float x = LEFT + (i + 0.5f) * WIDE / W, y = TOP + (j + 0.5f) * HIGH / H;
			float near2[5] = { 1e9f, 1e9f, 1e9f, 1e9f, 1e9f };		// squared distance to the nearest tube of each colour
			for (const Tube& t : tubes) if (t.colour != POST) near2[t.colour] = std::min(near2[t.colour], flat_distance2(t, x, y));
			// It has to reach nothing by the edge of the rectangle, or the edge would show.
			const float edge = std::min(std::min(i + 0.5f, W - i - 0.5f) * WIDE / W, std::min(j + 0.5f, H - j - 0.5f) * HIGH / H) / 11;
			const float fade = edge >= 1 ? 1 : edge * edge * (3 - 2 * edge);
			for (int c = 0; c < 5; c++) for (int k = 0; k < 3; k++) halo[static_cast<size_t>(j) * W + i].c[k] += colour(c)[k] * 0.6f * fade / (1 + near2[c] / 9);
		}

		cw = static_cast<int>(WIDE / CELL); ch = static_cast<int>(HIGH / CELL);
		cells.assign(static_cast<size_t>(cw) * ch, {});
		const float most = NEAR_ + CELL * 0.7072f;
		for (int j = 0; j < ch; j++) for (int i = 0; i < cw; i++)
			for (size_t k = 0; k < tubes.size(); k++)
				if (flat_distance2(tubes[k], LEFT + (i + 0.5f) * CELL, TOP + (j + 0.5f) * CELL) < most * most) cells[static_cast<size_t>(j) * cw + i].push_back(static_cast<uint8_t>(k));
	}

	// The halo at u, v on the wall. False = outside it.
	bool light_at(float u, float v, float* out) const
	{
		const float x = (u - u0) / du, y = (v - v0) / dv;
		if (x <= 0 || x >= 1 || y <= 0 || y >= 1) return false;
		const float px = std::max(x * W - 0.5f, 0.0f), py = std::max(y * H - 0.5f, 0.0f);
		const int i = std::min(static_cast<int>(px), W - 2), j = std::min(static_cast<int>(py), H - 2);
		const float a = std::min(px - i, 1.0f), b = std::min(py - j, 1.0f);
		for (int c = 0; c < 3; c++) {
			const Halo* S = &halo[static_cast<size_t>(j) * W + i];
			out[c] = (S[0].c[c] * (1 - a) + S[1].c[c] * a) * (1 - b) + (S[W].c[c] * (1 - a) + S[W + 1].c[c] * a) * b;
		}
		return true;
	}

	// Did the ray that reached the wall at u, v pass through a tube on its way? `back` is the way it came from (unit length:
	// x along the wall's u, y along its v, z out of the wall). `size` is how much of the world one screen pixel covers.
	struct Hit { float cover = 0; Vec3 n; float facing = 0; int colour = POST; };	// cover: share of the pixel. facing: 1 in the middle of the tube, 0 at its rim
	bool tube_at(float u, float v, const Vec3& back, float size, Hit& hit) const
	{
		if (back.z < 1e-3f) return false;
		const Vec3 P = { LEFT + (u - u0) / du * WIDE, TOP + (v - v0) / dv * HIGH, 0 };
		// Seen from straight in front, the last stretch of the ray is a short line on the wall. Most are nowhere near a tube.
		const float far_ = (OUT + THICK) / back.z, mx = P.x + back.x * far_ * 0.5f, my = P.y + back.y * far_ * 0.5f;
		const float half = 0.5f * far_ * std::sqrt(back.x * back.x + back.y * back.y), pixel = std::max(size * scale, 1e-3f), room = half + THICK + pixel;
		if (mx < bx0 - 7 - room || mx > bx1 + 6 + room || my < by0 - 5 - room || my > by1 + 3 + room) return false;
		float nearest = -1e9f;
		// Seen from in front the ray is a straight line, and most tubes lie wholly to one side of it: a quick test.
		const float flat = std::sqrt(back.x * back.x + back.y * back.y), sx = flat > 1e-6f ? -back.y / flat : 1, sy = flat > 1e-6f ? back.x / flat : 0;
		const float middle = P.x * sx + P.y * sy, beside = THICK + pixel * 0.5f;
		auto test = [&](const Tube& t) {
			const float ta = t.a.x * sx + t.a.y * sy - middle, tb = t.b.x * sx + t.b.y * sy - middle;
			if ((ta > beside && tb > beside) || (ta < -beside && tb < -beside)) return;
			// Look along the ray, so it's a point: how far is that from the tube's middle line?
			const Vec3 along = t.b - t.a, w = t.a - P;
			const Vec3 A = along - back * along.dot(back), B = w - back * w.dot(back);
			const float l2 = A.dot(A), s = l2 > 1e-9f ? std::min(std::max(-B.dot(A) / l2, 0.0f), 1.0f) : 1;
			const Vec3 e = B + A * s;
			const float d2 = e.dot(e), rim = THICK + pixel * 0.5f;
			if (d2 >= rim * rim) return;
			const float d = std::sqrt(d2), cover = std::min((rim - d) / pixel, 1.0f) * std::min(2 * THICK / pixel, 1.0f);
			const float facing = std::sqrt(std::max(1 - d2 / (THICK * THICK), 0.0f));
			// How near to you the ray meets the glass: bigger is nearer. A tube seen end on is met earlier than its thickness.
			const float slope = s > 0 && s < 1 ? std::max(std::sqrt(l2 / along.dot(along)), 0.2f) : 1;
			const float depth = std::min((t.a + along * s).dot(back) + THICK * facing / slope, std::max(t.a.dot(back), t.b.dot(back)) + THICK * facing);
			if (cover < hit.cover - 0.01f || (cover < hit.cover + 0.01f && depth <= nearest)) return;
			nearest = depth;
			hit.cover = cover; hit.colour = t.colour;
			hit.facing = facing;
			hit.n = back * hit.facing - e * (1 / THICK);
		};
		if (room <= NEAR_) {
			const int i = static_cast<int>(std::floor((mx - LEFT) / CELL)), j = static_cast<int>(std::floor((my - TOP) / CELL));
			if (i < 0 || j < 0 || i >= cw || j >= ch) return false;
			for (uint8_t k : cells[static_cast<size_t>(j) * cw + i]) test(tubes[k]);
		}
		else for (const Tube& t : tubes) test(t);		// seen from the side, or from far away
		return hit.cover > 0;
	}

	// The shadow of a lamp at L (in world units, as the wall sees it: along u, along v, and out), `lamp` across from its middle.
	// Looking from the wall towards the lamp is the same as looking from the eye towards the wall: is there a tube in between?
	void cast_shadow(size_t which, const Vec3& L, float lamp, float wallA, float wallB)
	{
		if (L.z <= OUT / scale) return;		// behind the sign
		sw = 1024; sh = static_cast<int>(sw * HIGH / WIDE);
		if (shade.size() <= which) shade.resize(which + 1);
		std::vector<uint8_t>& S = shade[which];
		S.assign(static_cast<size_t>(sw) * sh, 0);
		for (int j = 0; j < sh; j++) for (int i = 0; i < sw; i++) {
			const float u = u0 + (i + 0.5f) / sw * du, v = v0 + (j + 0.5f) / sh * dv;
			const Vec3 d = { L.x - u * wallA, L.y - v * wallB, L.z };
			const float len = d.length(), gap = OUT / scale * len / L.z;		// from the wall to the tube, along the ray
			const float soft = std::max(2 * lamp * gap / len, 2 / (scale * sw / WIDE));	// the lamp's width, seen past the tube
			Hit h;
			if (tube_at(u, v, d * (1 / len), soft, h)) S[static_cast<size_t>(j) * sw + i] = static_cast<uint8_t>(255 * h.cover * (h.colour == POST ? 1.0f : 0.8f));	// milky glass lets a little through
		}
	}

	inline float shade_at(size_t which, float u, float v) const
	{
		if (which >= shade.size() || shade[which].empty()) return 0;
		const float x = (u - u0) / du * sw - 0.5f, y = (v - v0) / dv * sh - 0.5f;
		if (!(x >= 0 && y >= 0 && x < sw - 1 && y < sh - 1)) return 0;
		const int i = static_cast<int>(x), j = static_cast<int>(y); const float a = x - i, b = y - j;
		const uint8_t* s = &shade[which][static_cast<size_t>(j) * sw + i];
		return ((s[0] * (1 - a) + s[1] * a) * (1 - b) + (s[sw] * (1 - a) + s[sw + 1] * a) * b) * (1.0f / 255);
	}
};
