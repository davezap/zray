#pragma once
// The neon sign: "zRay" in bent glass tubes, drawn as light on a wall.
//
// It isn't an object. The wall it hangs on stays one flat plane, so rays cost the same as before, and shade() adds the
// sign's light to the pixels inside its rectangle. The picture is worked out once at the start, from a list of lines:
// each texel's brightness depends only on how far it is from the nearest tube. No picture file is needed.

#include <algorithm>
#include <cmath>
#include <vector>

#include "z_types.h"

struct NeonSign
{
	// `tube` is the glowing glass, seen as it is. `halo` is light falling on the wall round it, so it's multiplied by the
	// wall's own colour and the stone shows up in it.
	struct Texel { float tube[3] = {}, halo[3] = {}; };		// r, g, b
	struct Mip { int W, H; std::vector<Texel> t; };
	std::vector<Mip> mips;									// [0] is full size, each one after it is half as big
	float u0 = 0, v0 = 0, du = 1, dv = 1;					// its rectangle, in the wall's own u, v
	float texels_per_unit = 1;								// of [0], per unit of world

	// The drawing is in its own units: the lettering is about 100 wide and 45 high, with y downwards.
	static constexpr float LEFT = -14, TOP = -12, WIDE = 128, HIGH = 74;
	struct Line { float x0, y0, x1, y1; int colour; };

	static std::vector<Line> lines()
	{
		std::vector<Line> L;
		const float PI = 3.14159265f;
		auto path = [&](int c, std::initializer_list<UV> p) { for (auto a = p.begin(), b = a + 1; b != p.end(); a++, b++) L.push_back({ a->u, a->v, b->u, b->v, c }); };
		auto arc = [&](int c, float x, float y, float r, float from, float to) {
			const int N = 16;
			for (int k = 0; k < N; k++) {
				const float a = (from + (to - from) * k / N) * PI / 180, b = (from + (to - from) * (k + 1) / N) * PI / 180;
				L.push_back({ x + r * std::cos(a), y + r * std::sin(a), x + r * std::cos(b), y + r * std::sin(b), c });
			}
		};
		path(0, { { 5, 7 }, { 27, 7 }, { 6, 44 }, { 96, 44 } });				// z, its foot shooting off as a ray of light
		path(1, { { 35, 34 }, { 35, 10 }, { 42, 10 } });						// R
		arc(1, 42, 16, 6, -90, 90);
		path(1, { { 42, 22 }, { 35, 22 } }); path(1, { { 41, 22 }, { 49, 34 } });
		arc(1, 59, 27, 7, 0, 360); path(1, { { 66, 19.5f }, { 66, 34 } });		// a
		path(1, { { 72, 19.5f }, { 78.5f, 32 } }); path(1, { { 85, 19.5f }, { 75, 39 } });	// y
		for (int k = 0; k < 8; k++) {											// a spark
			const float a = k * PI / 4, in = 2.6f, out = k & 1 ? 5.0f : 7.0f;
			L.push_back({ 93 + in * std::cos(a), 11 + in * std::sin(a), 93 + out * std::cos(a), 11 + out * std::sin(a), 2 });
		}
		return L;
	}

	static const float* colour(int c)
	{
		static const float C[3][3] = { { 0.02f, 0.6f, 1.0f }, { 1.0f, 0.08f, 0.55f }, { 1.0f, 0.6f, 0.1f } };	// blue-green, pink, amber
		return C[c];
	}

	void draw(int W)
	{
		const int H = static_cast<int>(W * HIGH / WIDE);
		const std::vector<Line> L = lines();
		Mip M = { W, H, std::vector<Texel>(static_cast<size_t>(W) * H) };
		for (int j = 0; j < H; j++) for (int i = 0; i < W; i++) {
			const float x = LEFT + (i + 0.5f) * WIDE / W, y = TOP + (j + 0.5f) * HIGH / H;
			float near2[3] = { 1e9f, 1e9f, 1e9f };		// squared distance to the nearest tube of each colour
			for (const Line& l : L) {
				const float dx = l.x1 - l.x0, dy = l.y1 - l.y0, t = std::min(std::max(((x - l.x0) * dx + (y - l.y0) * dy) / (dx * dx + dy * dy), 0.0f), 1.0f);
				const float ex = x - l.x0 - dx * t, ey = y - l.y0 - dy * t;
				near2[l.colour] = std::min(near2[l.colour], ex * ex + ey * ey);
			}
			// The halo has to reach nothing by the edge of the rectangle, or the edge would show.
			const float edge = std::min(std::min(i + 0.5f, W - i - 0.5f) * WIDE / W, std::min(j + 0.5f, H - j - 0.5f) * HIGH / H) / 11;
			const float fade = edge >= 1 ? 1 : edge * edge * (3 - 2 * edge);
			Texel& T = M.t[static_cast<size_t>(j) * W + i];
			for (int c = 0; c < 3; c++) {
				const float d2 = near2[c], glass = std::exp(-d2 / 0.75f), core = std::exp(-d2 / 0.16f), halo = 0.45f * fade / (1 + d2 / 7);
				for (int k = 0; k < 3; k++) { T.tube[k] += colour(c)[k] * glass * 1.2f + core * 0.55f; T.halo[k] += colour(c)[k] * halo; }
			}
		}
		mips.clear(); mips.push_back(std::move(M));
		while (mips.back().W > 8 && mips.back().H > 8) {
			const Mip& A = mips.back();
			Mip B = { A.W / 2, A.H / 2, {} }; B.t.resize(static_cast<size_t>(B.W) * B.H);
			for (int j = 0; j < B.H; j++) for (int i = 0; i < B.W; i++) {
				Texel& T = B.t[static_cast<size_t>(j) * B.W + i];
				for (int q = 0; q < 4; q++) {
					const Texel& S = A.t[static_cast<size_t>(j * 2 + (q >> 1)) * A.W + i * 2 + (q & 1)];
					for (int k = 0; k < 3; k++) { T.tube[k] += S.tube[k] * 0.25f; T.halo[k] += S.halo[k] * 0.25f; }
				}
			}
			mips.push_back(std::move(B));
		}
	}

	// Hang it on a wall, with the middle at u, v and `width` units of world across.
	void hang(const ZRay_Object& wall, float u, float v, float width)
	{
		du = width / wall.dA_len; dv = width * HIGH / WIDE / wall.dB_len;
		u0 = u - du / 2; v0 = v - dv / 2;
		texels_per_unit = mips[0].W / width;
	}

	// The sign at u, v on its wall. `size` is how much of the world one screen pixel covers there. False = outside it.
	bool at(float u, float v, float size, Texel& out) const
	{
		const float x = (u - u0) / du, y = (v - v0) / dv;
		if (x <= 0 || x >= 1 || y <= 0 || y >= 1) return false;
		const float texels = size * texels_per_unit, level = std::min(texels > 1 ? std::log2(texels) : 0.0f, static_cast<float>(mips.size() - 1));
		const int l = static_cast<int>(level); const float f = level - l;
		out = Texel();
		auto add = [&](int k, float share) {
			const Mip& M = mips[k];
			const float px = std::max(x * M.W - 0.5f, 0.0f), py = std::max(y * M.H - 0.5f, 0.0f);
			const int i = std::min(static_cast<int>(px), M.W - 2), j = std::min(static_cast<int>(py), M.H - 2);
			const float a = std::min(px - i, 1.0f), b = std::min(py - j, 1.0f);
			for (int q = 0; q < 4; q++) {
				const float w = share * (q & 1 ? a : 1 - a) * (q & 2 ? b : 1 - b);
				const Texel& S = M.t[static_cast<size_t>(j + (q >> 1)) * M.W + i + (q & 1)];
				for (int c = 0; c < 3; c++) { out.tube[c] += S.tube[c] * w; out.halo[c] += S.halo[c] * w; }
			}
		};
		add(l, 1 - f);
		if (f > 0) add(l + 1, f);
		return true;
	}
};
